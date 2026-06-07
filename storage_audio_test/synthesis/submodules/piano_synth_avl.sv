// piano_synth_avl.sv
// Avalon-MM PCM stream + monophonic 88-key DDS piano synth for DE2-115 LINE OUT.
//
// Register map, byte offsets from PIANO_SYNTH_AVL_0_BASE:
//   0x00 NOTE     R/W [7:0]  MIDI note, valid piano range is 21..108
//   0x04 VELOCITY R/W [6:0]  note velocity
//   0x08 CONTROL  R/W bit0 synth_enable, bit1 gate, bit2 retrigger W1P,
//                      bit3 mute_all, bit4 stream_enable,
//                      bit5 fifo_reset W1P, bit6 sample_reset W1P
//   0x0C STATUS   R   bit0 codec_ready, bit1 piano_active, bit2 valid_note,
//                      bit3 fifo_empty, bit4 fifo_almost_empty,
//                      bit5 fifo_underflow, bit6 fifo_full
//   0x10 VERSION  R   0xA3850088
//   0x14 PCM_FIFO_DATA W two signed PCM16 mono samples, little-endian halves
//   0x18 PCM_FIFO_SPACE R free 32-bit words in the PCM FIFO
//   0x1C SAMPLE_COUNT R codec frame counter while stream_enable is set

module piano_synth_avl (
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

    // WM8731 audio CODEC pins
    output logic        AUD_XCK,
    output logic        AUD_BCLK,
    output logic        AUD_DACLRCK,
    output logic        AUD_DACDAT,

    // Shared I2C bus used to configure WM8731
    output logic        I2C_SCLK,
    inout  wire         I2C_SDAT
);

    localparam logic [31:0] VERSION = 32'hA385_0088;

    logic reset_n;
    assign reset_n = ~RESET;

    // ------------------------------------------------------------------
    // WM8731 I2C configuration. This block is copied locally from the
    // known-good standalone speaker/audio FIFO tests.
    // ------------------------------------------------------------------
    logic codec_config_done;
    logic codec_config_busy;
    logic i2c_sda_drive_low;

    assign I2C_SDAT = i2c_sda_drive_low ? 1'b0 : 1'bz;

    wm8731_config codec_cfg (
        .clk               (CLK),
        .reset_n           (reset_n),
        .done              (codec_config_done),
        .busy              (codec_config_busy),
        .i2c_sclk          (I2C_SCLK),
        .i2c_sda_drive_low (i2c_sda_drive_low)
    );

    // ------------------------------------------------------------------
    // Avalon-visible control state
    // ------------------------------------------------------------------
    logic [7:0] midi_note;
    logic [6:0] velocity;
    logic       synth_enable;
    logic       gate;
    logic       mute_all;
    logic       stream_enable;

    logic [31:0] phase_acc;
    logic [31:0] phase_step;
    logic [9:0]  env_level;
    logic signed [15:0] synth_sample;
    logic signed [15:0] stream_sample;
    logic signed [15:0] mixed_sample;

    localparam int FIFO_WORDS = 4096;
    localparam int FIFO_ADDR_BITS = 12;
    localparam int FIFO_ALMOST_EMPTY_WORDS = 256;
    localparam logic [FIFO_ADDR_BITS:0] FIFO_WORDS_VALUE = FIFO_WORDS;
    localparam logic [FIFO_ADDR_BITS:0] FIFO_ALMOST_EMPTY_VALUE = FIFO_ALMOST_EMPTY_WORDS;

    logic [31:0] pcm_fifo [0:FIFO_WORDS-1];
    logic [FIFO_ADDR_BITS-1:0] fifo_wr_ptr;
    logic [FIFO_ADDR_BITS-1:0] fifo_rd_ptr;
    logic [FIFO_ADDR_BITS:0]   fifo_count;
    logic [31:0] fifo_play_word;
    logic        fifo_half_select;
    logic        fifo_underflow;
    logic [31:0] sample_count;

    wire note_write_req = avs_chipselect && avs_write && (avs_address == 3'd0) && avs_byteenable[0];
    wire vel_write_req  = avs_chipselect && avs_write && (avs_address == 3'd1) && avs_byteenable[0];
    wire ctrl_write_req = avs_chipselect && avs_write && (avs_address == 3'd2) && avs_byteenable[0];
    wire fifo_write_req = avs_chipselect && avs_write && (avs_address == 3'd5);
    wire retrigger_req  = ctrl_write_req && avs_writedata[2];
    wire gate_rise_req  = ctrl_write_req && avs_writedata[1] && !gate;
    wire note_retrig_req = note_write_req && gate;
    wire fifo_reset_req = ctrl_write_req && avs_writedata[5];
    wire sample_reset_req = ctrl_write_req && avs_writedata[6];

    wire valid_note = (midi_note >= 8'd21) && (midi_note <= 8'd108);
    wire piano_active = synth_enable && codec_config_done && !mute_all && valid_note &&
                  gate && (velocity != 7'd0) && (env_level != 10'd0);
    wire fifo_empty = (fifo_count == '0);
    wire fifo_full = (fifo_count == FIFO_WORDS_VALUE);
    wire fifo_almost_empty = (fifo_count <= FIFO_ALMOST_EMPTY_VALUE);
    wire [FIFO_ADDR_BITS:0] fifo_space_words = FIFO_WORDS_VALUE - fifo_count;

    function automatic logic [31:0] phase_step_for_midi(input logic [7:0] note);
        begin
            unique case (note)
                8'd21: phase_step_for_midi = 32'd2418926; // A0 27.500 Hz
                8'd22: phase_step_for_midi = 32'd2562762; // A#0 29.135 Hz
                8'd23: phase_step_for_midi = 32'd2715152; // B0 30.868 Hz
                8'd24: phase_step_for_midi = 32'd2876604; // C1 32.703 Hz
                8'd25: phase_step_for_midi = 32'd3047655; // C#1 34.648 Hz
                8'd26: phase_step_for_midi = 32'd3228878; // D1 36.708 Hz
                8'd27: phase_step_for_midi = 32'd3420877; // D#1 38.891 Hz
                8'd28: phase_step_for_midi = 32'd3624293; // E1 41.203 Hz
                8'd29: phase_step_for_midi = 32'd3839805; // F1 43.654 Hz
                8'd30: phase_step_for_midi = 32'd4068132; // F#1 46.249 Hz
                8'd31: phase_step_for_midi = 32'd4310035; // G1 48.999 Hz
                8'd32: phase_step_for_midi = 32'd4566323; // G#1 51.913 Hz
                8'd33: phase_step_for_midi = 32'd4837851; // A1 55.000 Hz
                8'd34: phase_step_for_midi = 32'd5125525; // A#1 58.270 Hz
                8'd35: phase_step_for_midi = 32'd5430304; // B1 61.735 Hz
                8'd36: phase_step_for_midi = 32'd5753207; // C2 65.406 Hz
                8'd37: phase_step_for_midi = 32'd6095311; // C#2 69.296 Hz
                8'd38: phase_step_for_midi = 32'd6457757; // D2 73.416 Hz
                8'd39: phase_step_for_midi = 32'd6841755; // D#2 77.782 Hz
                8'd40: phase_step_for_midi = 32'd7248587; // E2 82.407 Hz
                8'd41: phase_step_for_midi = 32'd7679610; // F2 87.307 Hz
                8'd42: phase_step_for_midi = 32'd8136263; // F#2 92.499 Hz
                8'd43: phase_step_for_midi = 32'd8620071; // G2 97.999 Hz
                8'd44: phase_step_for_midi = 32'd9132647; // G#2 103.826 Hz
                8'd45: phase_step_for_midi = 32'd9675702; // A2 110.000 Hz
                8'd46: phase_step_for_midi = 32'd10251050; // A#2 116.541 Hz
                8'd47: phase_step_for_midi = 32'd10860609; // B2 123.471 Hz
                8'd48: phase_step_for_midi = 32'd11506414; // C3 130.813 Hz
                8'd49: phase_step_for_midi = 32'd12190621; // C#3 138.591 Hz
                8'd50: phase_step_for_midi = 32'd12915513; // D3 146.832 Hz
                8'd51: phase_step_for_midi = 32'd13683509; // D#3 155.563 Hz
                8'd52: phase_step_for_midi = 32'd14497173; // E3 164.814 Hz
                8'd53: phase_step_for_midi = 32'd15359220; // F3 174.614 Hz
                8'd54: phase_step_for_midi = 32'd16272527; // F#3 184.997 Hz
                8'd55: phase_step_for_midi = 32'd17240142; // G3 195.998 Hz
                8'd56: phase_step_for_midi = 32'd18265294; // G#3 207.652 Hz
                8'd57: phase_step_for_midi = 32'd19351405; // A3 220.000 Hz
                8'd58: phase_step_for_midi = 32'd20502099; // A#3 233.082 Hz
                8'd59: phase_step_for_midi = 32'd21721217; // B3 246.942 Hz
                8'd60: phase_step_for_midi = 32'd23012828; // C4 261.626 Hz
                8'd61: phase_step_for_midi = 32'd24381242; // C#4 277.183 Hz
                8'd62: phase_step_for_midi = 32'd25831026; // D4 293.665 Hz
                8'd63: phase_step_for_midi = 32'd27367019; // D#4 311.127 Hz
                8'd64: phase_step_for_midi = 32'd28994347; // E4 329.628 Hz
                8'd65: phase_step_for_midi = 32'd30718440; // F4 349.228 Hz
                8'd66: phase_step_for_midi = 32'd32545054; // F#4 369.994 Hz
                8'd67: phase_step_for_midi = 32'd34480283; // G4 391.995 Hz
                8'd68: phase_step_for_midi = 32'd36530588; // G#4 415.305 Hz
                8'd69: phase_step_for_midi = 32'd38702809; // A4 440.000 Hz
                8'd70: phase_step_for_midi = 32'd41004198; // A#4 466.164 Hz
                8'd71: phase_step_for_midi = 32'd43442435; // B4 493.883 Hz
                8'd72: phase_step_for_midi = 32'd46025656; // C5 523.251 Hz
                8'd73: phase_step_for_midi = 32'd48762484; // C#5 554.365 Hz
                8'd74: phase_step_for_midi = 32'd51662052; // D5 587.330 Hz
                8'd75: phase_step_for_midi = 32'd54734038; // D#5 622.254 Hz
                8'd76: phase_step_for_midi = 32'd57988693; // E5 659.255 Hz
                8'd77: phase_step_for_midi = 32'd61436880; // F5 698.456 Hz
                8'd78: phase_step_for_midi = 32'd65090107; // F#5 739.989 Hz
                8'd79: phase_step_for_midi = 32'd68960566; // G5 783.991 Hz
                8'd80: phase_step_for_midi = 32'd73061175; // G#5 830.609 Hz
                8'd81: phase_step_for_midi = 32'd77405619; // A5 880.000 Hz
                8'd82: phase_step_for_midi = 32'd82008396; // A#5 932.328 Hz
                8'd83: phase_step_for_midi = 32'd86884869; // B5 987.767 Hz
                8'd84: phase_step_for_midi = 32'd92051312; // C6 1046.502 Hz
                8'd85: phase_step_for_midi = 32'd97524968; // C#6 1108.731 Hz
                8'd86: phase_step_for_midi = 32'd103324105; // D6 1174.659 Hz
                8'd87: phase_step_for_midi = 32'd109468076; // D#6 1244.508 Hz
                8'd88: phase_step_for_midi = 32'd115977386; // E6 1318.510 Hz
                8'd89: phase_step_for_midi = 32'd122873760; // F6 1396.913 Hz
                8'd90: phase_step_for_midi = 32'd130180214; // F#6 1479.978 Hz
                8'd91: phase_step_for_midi = 32'd137921133; // G6 1567.982 Hz
                8'd92: phase_step_for_midi = 32'd146122350; // G#6 1661.219 Hz
                8'd93: phase_step_for_midi = 32'd154811237; // A6 1760.000 Hz
                8'd94: phase_step_for_midi = 32'd164016792; // A#6 1864.655 Hz
                8'd95: phase_step_for_midi = 32'd173769738; // B6 1975.533 Hz
                8'd96: phase_step_for_midi = 32'd184102625; // C7 2093.005 Hz
                8'd97: phase_step_for_midi = 32'd195049936; // C#7 2217.461 Hz
                8'd98: phase_step_for_midi = 32'd206648209; // D7 2349.318 Hz
                8'd99: phase_step_for_midi = 32'd218936151; // D#7 2489.016 Hz
                8'd100: phase_step_for_midi = 32'd231954772; // E7 2637.020 Hz
                8'd101: phase_step_for_midi = 32'd245747521; // F7 2793.826 Hz
                8'd102: phase_step_for_midi = 32'd260360429; // F#7 2959.955 Hz
                8'd103: phase_step_for_midi = 32'd275842266; // G7 3135.963 Hz
                8'd104: phase_step_for_midi = 32'd292244700; // G#7 3322.438 Hz
                8'd105: phase_step_for_midi = 32'd309622474; // A7 3520.000 Hz
                8'd106: phase_step_for_midi = 32'd328033585; // A#7 3729.310 Hz
                8'd107: phase_step_for_midi = 32'd347539477; // B7 3951.066 Hz
                8'd108: phase_step_for_midi = 32'd368205249; // C8 4186.009 Hz
                default: phase_step_for_midi = 32'd0;
            endcase
        end
    endfunction

    function automatic logic signed [12:0] sine64(input logic [5:0] idx);
        begin
            unique case (idx)
                6'd0: sine64 = 13'sd0;
                6'd1: sine64 = 13'sd401;
                6'd2: sine64 = 13'sd799;
                6'd3: sine64 = 13'sd1189;
                6'd4: sine64 = 13'sd1567;
                6'd5: sine64 = 13'sd1930;
                6'd6: sine64 = 13'sd2275;
                6'd7: sine64 = 13'sd2598;
                6'd8: sine64 = 13'sd2896;
                6'd9: sine64 = 13'sd3165;
                6'd10: sine64 = 13'sd3405;
                6'd11: sine64 = 13'sd3611;
                6'd12: sine64 = 13'sd3783;
                6'd13: sine64 = 13'sd3919;
                6'd14: sine64 = 13'sd4016;
                6'd15: sine64 = 13'sd4075;
                6'd16: sine64 = 13'sd4095;
                6'd17: sine64 = 13'sd4075;
                6'd18: sine64 = 13'sd4016;
                6'd19: sine64 = 13'sd3919;
                6'd20: sine64 = 13'sd3783;
                6'd21: sine64 = 13'sd3611;
                6'd22: sine64 = 13'sd3405;
                6'd23: sine64 = 13'sd3165;
                6'd24: sine64 = 13'sd2896;
                6'd25: sine64 = 13'sd2598;
                6'd26: sine64 = 13'sd2275;
                6'd27: sine64 = 13'sd1930;
                6'd28: sine64 = 13'sd1567;
                6'd29: sine64 = 13'sd1189;
                6'd30: sine64 = 13'sd799;
                6'd31: sine64 = 13'sd401;
                6'd32: sine64 = 13'sd0;
                6'd33: sine64 = -13'sd401;
                6'd34: sine64 = -13'sd799;
                6'd35: sine64 = -13'sd1189;
                6'd36: sine64 = -13'sd1567;
                6'd37: sine64 = -13'sd1930;
                6'd38: sine64 = -13'sd2275;
                6'd39: sine64 = -13'sd2598;
                6'd40: sine64 = -13'sd2896;
                6'd41: sine64 = -13'sd3165;
                6'd42: sine64 = -13'sd3405;
                6'd43: sine64 = -13'sd3611;
                6'd44: sine64 = -13'sd3783;
                6'd45: sine64 = -13'sd3919;
                6'd46: sine64 = -13'sd4016;
                6'd47: sine64 = -13'sd4075;
                6'd48: sine64 = -13'sd4095;
                6'd49: sine64 = -13'sd4075;
                6'd50: sine64 = -13'sd4016;
                6'd51: sine64 = -13'sd3919;
                6'd52: sine64 = -13'sd3783;
                6'd53: sine64 = -13'sd3611;
                6'd54: sine64 = -13'sd3405;
                6'd55: sine64 = -13'sd3165;
                6'd56: sine64 = -13'sd2896;
                6'd57: sine64 = -13'sd2598;
                6'd58: sine64 = -13'sd2275;
                6'd59: sine64 = -13'sd1930;
                6'd60: sine64 = -13'sd1567;
                6'd61: sine64 = -13'sd1189;
                6'd62: sine64 = -13'sd799;
                6'd63: sine64 = -13'sd401;
                default: sine64 = 13'sd0;
            endcase
        end
    endfunction

    function automatic logic signed [15:0] render_sample(
        input logic [31:0] ph,
        input logic [6:0]  vel,
        input logic [9:0]  env
    );
        logic [31:0] ph3;
        logic signed [12:0] fundamental;
        logic signed [12:0] harmonic2;
        logic signed [12:0] harmonic3;
        logic signed [17:0] mix;
        logic signed [47:0] scaled;
        begin
            ph3 = ph + (ph << 1);
            fundamental = sine64(ph[31:26]);
            harmonic2   = sine64(ph[30:25]);
            harmonic3   = sine64(ph3[31:26]);
            mix = {{5{fundamental[12]}}, fundamental} +
                  ({{5{harmonic2[12]}}, harmonic2} >>> 2) +
                  ({{5{harmonic3[12]}}, harmonic3} >>> 3);
            scaled = mix * $signed({1'b0, vel}) * $signed({1'b0, env});
            render_sample = scaled >>> 15;
        end
    endfunction

    function automatic logic signed [15:0] saturate16(input logic signed [18:0] value);
        begin
            if (value > 19'sd32767) begin
                saturate16 = 16'sd32767;
            end else if (value < -19'sd32768) begin
                saturate16 = -16'sd32768;
            end else begin
                saturate16 = value[15:0];
            end
        end
    endfunction

    always_comb begin
        if (mute_all) begin
            mixed_sample = 16'sd0;
        end else begin
            mixed_sample = saturate16(
                ($signed({{3{stream_sample[15]}}, stream_sample}) >>> 1) +
                ($signed({{3{synth_sample[15]}}, synth_sample}) >>> 1)
            );
        end
    end

    always_comb begin
        unique case (avs_address)
            3'd0: avs_readdata = {24'h0, midi_note};
            3'd1: avs_readdata = {25'h0, velocity};
            3'd2: avs_readdata = {27'h0, stream_enable, mute_all, 1'b0, gate, synth_enable};
            3'd3: avs_readdata = {25'h0, fifo_full, fifo_underflow, fifo_almost_empty,
                                   fifo_empty, valid_note, piano_active, codec_config_done};
            3'd4: avs_readdata = VERSION;
            3'd5: avs_readdata = 32'h0;
            3'd6: avs_readdata = {19'h0, fifo_space_words};
            3'd7: avs_readdata = sample_count;
            default: avs_readdata = 32'h0;
        endcase
    end

    // ------------------------------------------------------------------
    // Left-justified 16-bit stereo serializer.
    // MCLK = 12.5 MHz. LRCK = approximately 48.828 kHz.
    // ------------------------------------------------------------------
    logic [1:0] mclk_div;
    always_ff @(posedge CLK or negedge reset_n) begin
        if (!reset_n) begin
            mclk_div <= 2'b00;
        end else begin
            mclk_div <= mclk_div + 1'b1;
        end
    end
    assign AUD_XCK = mclk_div[1];

    localparam int BCLK_HALF_DIV = 16; // 50 MHz / (2*16) = 1.5625 MHz BCLK
    localparam logic [9:0] ENV_MAX = 10'd1023;
    localparam logic [9:0] ATTACK_STEP = 10'd10;
    localparam logic [9:0] RELEASE_STEP = 10'd4;

    logic [4:0] bclk_div_cnt;
    logic [4:0] bit_index;
    logic [15:0] current_left;
    logic [15:0] current_right;
    logic        frame_advance;

    function automatic logic serial_bit(
        input logic [4:0] idx,
        input logic [15:0] left_sample,
        input logic [15:0] right_sample
    );
        begin
            if (idx < 5'd16) begin
                serial_bit = left_sample[15 - idx];
            end else begin
                serial_bit = right_sample[31 - idx];
            end
        end
    endfunction

    always_ff @(posedge CLK or negedge reset_n) begin
        if (!reset_n) begin
            bclk_div_cnt <= '0;
            bit_index    <= 5'd31;
            current_left <= 16'h0000;
            current_right <= 16'h0000;
            AUD_BCLK     <= 1'b0;
            AUD_DACLRCK  <= 1'b0;
            AUD_DACDAT   <= 1'b0;
            frame_advance <= 1'b0;
        end else begin
            frame_advance <= 1'b0;

            if (bclk_div_cnt == BCLK_HALF_DIV - 1) begin
                bclk_div_cnt <= '0;
                AUD_BCLK <= ~AUD_BCLK;

                if (AUD_BCLK == 1'b1) begin
                    if (bit_index == 5'd31) begin
                        bit_index   <= 5'd0;
                        AUD_DACLRCK <= 1'b0;
                        current_left <= mixed_sample;
                        current_right <= mixed_sample;
                        AUD_DACDAT <= mixed_sample[15];
                        frame_advance <= 1'b1;
                    end else begin
                        bit_index   <= bit_index + 1'b1;
                        AUD_DACLRCK <= ((bit_index + 1'b1) >= 5'd16);
                        AUD_DACDAT  <= serial_bit(bit_index + 1'b1, current_left, current_right);
                    end
                end
            end else begin
                bclk_div_cnt <= bclk_div_cnt + 1'b1;
            end
        end
    end

    always_ff @(posedge CLK or negedge reset_n) begin
        if (!reset_n) begin
            midi_note    <= 8'd69;
            velocity     <= 7'd96;
            synth_enable <= 1'b0;
            gate         <= 1'b0;
            mute_all     <= 1'b0;
            stream_enable <= 1'b0;
            phase_acc    <= 32'd0;
            phase_step   <= 32'd0;
            env_level    <= 10'd0;
            synth_sample <= 16'sd0;
            stream_sample <= 16'sd0;
            fifo_wr_ptr <= '0;
            fifo_rd_ptr <= '0;
            fifo_count <= '0;
            fifo_play_word <= 32'd0;
            fifo_half_select <= 1'b0;
            fifo_underflow <= 1'b0;
            sample_count <= 32'd0;
        end else begin
            if (note_write_req) begin
                midi_note <= avs_writedata[7:0];
            end
            if (vel_write_req) begin
                velocity <= avs_writedata[6:0];
            end
            if (ctrl_write_req) begin
                synth_enable <= avs_writedata[0];
                gate         <= avs_writedata[1];
                mute_all     <= avs_writedata[3];
                stream_enable <= avs_writedata[4];
            end

            if (sample_reset_req) begin
                sample_count <= 32'd0;
            end

            if (fifo_reset_req) begin
                fifo_wr_ptr <= '0;
                fifo_rd_ptr <= '0;
                fifo_count <= '0;
                fifo_play_word <= 32'd0;
                fifo_half_select <= 1'b0;
                fifo_underflow <= 1'b0;
                stream_sample <= 16'sd0;
            end else begin
                if (fifo_write_req && !fifo_full) begin
                    pcm_fifo[fifo_wr_ptr] <= avs_writedata;
                    fifo_wr_ptr <= fifo_wr_ptr + 1'b1;
                    fifo_count <= fifo_count + 1'b1;
                end
            end

            phase_step <= phase_step_for_midi(note_write_req ? avs_writedata[7:0] : midi_note);

            if (frame_advance) begin
                if (stream_enable) begin
                    if (sample_reset_req) begin
                        sample_count <= 32'd0;
                    end else begin
                        sample_count <= sample_count + 1'b1;
                    end

                    if (fifo_half_select) begin
                        stream_sample <= fifo_play_word[31:16];
                        fifo_half_select <= 1'b0;
                        if (!fifo_reset_req) begin
                            fifo_rd_ptr <= fifo_rd_ptr + 1'b1;
                            if (fifo_count != 0) begin
                                if (fifo_write_req && !fifo_full) begin
                                    fifo_count <= fifo_count;
                                end else begin
                                    fifo_count <= fifo_count - 1'b1;
                                end
                            end
                        end
                    end else if (fifo_count != 0) begin
                        fifo_play_word <= pcm_fifo[fifo_rd_ptr];
                        stream_sample <= pcm_fifo[fifo_rd_ptr][15:0];
                        fifo_half_select <= 1'b1;
                    end else begin
                        stream_sample <= 16'sd0;
                        fifo_underflow <= 1'b1;
                    end
                end else begin
                    stream_sample <= 16'sd0;
                    fifo_half_select <= 1'b0;
                end

                if (retrigger_req || gate_rise_req || note_retrig_req) begin
                    phase_acc <= 32'd0;
                    env_level <= 10'd0;
                    synth_sample <= 16'sd0;
                end else begin
                    if (synth_enable && !mute_all && valid_note && gate && (velocity != 7'd0)) begin
                        if (env_level > (ENV_MAX - ATTACK_STEP)) begin
                            env_level <= ENV_MAX;
                        end else begin
                            env_level <= env_level + ATTACK_STEP;
                        end
                    end else begin
                        if (env_level > RELEASE_STEP) begin
                            env_level <= env_level - RELEASE_STEP;
                        end else begin
                            env_level <= 10'd0;
                        end
                    end

                    if (synth_enable && !mute_all && valid_note && (env_level != 10'd0)) begin
                        phase_acc <= phase_acc + phase_step;
                        synth_sample <= render_sample(phase_acc, velocity, env_level);
                    end else begin
                        synth_sample <= 16'sd0;
                    end
                end
            end
        end
    end

endmodule


module wm8731_config (
    input  logic clk,
    input  logic reset_n,
    output logic done,
    output logic busy,
    output logic i2c_sclk,
    output logic i2c_sda_drive_low
);

    localparam int POWERUP_DELAY_CYCLES = 1_000_000; // 20 ms at 50 MHz
    localparam int NUM_CMDS = 9;

    function automatic logic [15:0] codec_cmd(input logic [3:0] idx);
        begin
            case (idx)
                4'd0: codec_cmd = 16'h1E00; // R15 reset
                4'd1: codec_cmd = 16'h0C00; // R6 power down: enable all blocks
                4'd2: codec_cmd = 16'h0E00; // R7 digital audio interface: left-justified, 16-bit
                4'd3: codec_cmd = 16'h1000; // R8 sampling control: normal mode, 256fs
                4'd4: codec_cmd = 16'h0812; // R4 analog path: DAC select, mic muted
                4'd5: codec_cmd = 16'h0A00; // R5 digital path: DAC unmuted, no de-emphasis
                4'd6: codec_cmd = 16'h0479; // R2 left headphone/line-out volume
                4'd7: codec_cmd = 16'h0679; // R3 right headphone/line-out volume
                4'd8: codec_cmd = 16'h1201; // R9 active control: active
                default: codec_cmd = 16'h1E00;
            endcase
        end
    endfunction

    logic writer_start;
    logic writer_busy;
    logic writer_done;
    logic [15:0] writer_word;

    i2c_write_word i2c_writer (
        .clk           (clk),
        .reset_n       (reset_n),
        .start         (writer_start),
        .word          (writer_word),
        .busy          (writer_busy),
        .done          (writer_done),
        .scl           (i2c_sclk),
        .sda_drive_low (i2c_sda_drive_low)
    );

    typedef enum logic [2:0] {
        CFG_DELAY,
        CFG_START,
        CFG_WAIT,
        CFG_NEXT,
        CFG_DONE
    } cfg_state_t;

    cfg_state_t state;
    logic [20:0] delay_cnt;
    logic [3:0] cmd_idx;

    assign busy = (state != CFG_DONE);

    always_ff @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            state        <= CFG_DELAY;
            delay_cnt    <= '0;
            cmd_idx      <= '0;
            writer_start <= 1'b0;
            writer_word  <= 16'h0000;
            done         <= 1'b0;
        end else begin
            writer_start <= 1'b0;
            case (state)
                CFG_DELAY: begin
                    done <= 1'b0;
                    if (delay_cnt == POWERUP_DELAY_CYCLES - 1) begin
                        delay_cnt <= '0;
                        cmd_idx <= '0;
                        state <= CFG_START;
                    end else begin
                        delay_cnt <= delay_cnt + 1'b1;
                    end
                end
                CFG_START: begin
                    writer_word  <= codec_cmd(cmd_idx);
                    writer_start <= 1'b1;
                    state        <= CFG_WAIT;
                end
                CFG_WAIT: begin
                    if (writer_done) begin
                        state <= CFG_NEXT;
                    end
                end
                CFG_NEXT: begin
                    if (cmd_idx == NUM_CMDS - 1) begin
                        done  <= 1'b1;
                        state <= CFG_DONE;
                    end else begin
                        cmd_idx <= cmd_idx + 1'b1;
                        state   <= CFG_START;
                    end
                end
                CFG_DONE: begin
                    done <= 1'b1;
                end
                default: begin
                    state <= CFG_DELAY;
                end
            endcase
        end
    end

endmodule


module i2c_write_word (
    input  logic clk,
    input  logic reset_n,
    input  logic start,
    input  logic [15:0] word,
    output logic busy,
    output logic done,
    output logic scl,
    output logic sda_drive_low
);

    localparam int CLK_HZ = 50_000_000;
    localparam int I2C_HZ = 100_000;
    localparam int PHASE_DIV = CLK_HZ / (I2C_HZ * 4);

    function automatic logic [7:0] tx_byte(input logic [1:0] idx, input logic [15:0] cmd);
        begin
            case (idx)
                2'd0: tx_byte = 8'h34;       // WM8731 7-bit address 0x1A + write bit
                2'd1: tx_byte = cmd[15:8];
                2'd2: tx_byte = cmd[7:0];
                default: tx_byte = 8'h00;
            endcase
        end
    endfunction

    typedef enum logic [3:0] {
        I2C_IDLE,
        I2C_START_1,
        I2C_START_2,
        I2C_START_3,
        I2C_BIT,
        I2C_ACK,
        I2C_STOP_1,
        I2C_STOP_2,
        I2C_STOP_3,
        I2C_FINISH
    } i2c_state_t;

    i2c_state_t state;
    logic [15:0] cmd_reg;
    logic [1:0] byte_idx;
    logic [2:0] bit_idx;
    logic [1:0] phase;
    logic [7:0] div_cnt;
    logic tick;
    logic [7:0] current_tx_byte;

    assign current_tx_byte = tx_byte(byte_idx, cmd_reg);

    always_ff @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            div_cnt <= '0;
            tick    <= 1'b0;
        end else begin
            if (busy) begin
                if (div_cnt == PHASE_DIV - 1) begin
                    div_cnt <= '0;
                    tick <= 1'b1;
                end else begin
                    div_cnt <= div_cnt + 1'b1;
                    tick <= 1'b0;
                end
            end else begin
                div_cnt <= '0;
                tick <= 1'b0;
            end
        end
    end

    always_ff @(posedge clk or negedge reset_n) begin
        if (!reset_n) begin
            state         <= I2C_IDLE;
            cmd_reg       <= 16'h0000;
            byte_idx      <= '0;
            bit_idx       <= 3'd7;
            phase         <= '0;
            busy          <= 1'b0;
            done          <= 1'b0;
            scl           <= 1'b1;
            sda_drive_low <= 1'b0;
        end else begin
            if (state == I2C_IDLE) begin
                done <= 1'b0;
                scl  <= 1'b1;
                sda_drive_low <= 1'b0;
                if (start) begin
                    cmd_reg  <= word;
                    busy     <= 1'b1;
                    byte_idx <= 2'd0;
                    bit_idx  <= 3'd7;
                    phase    <= 2'd0;
                    state    <= I2C_START_1;
                end
            end else if (tick) begin
                done <= 1'b0;
                case (state)
                    I2C_START_1: begin
                        scl <= 1'b1;
                        sda_drive_low <= 1'b0;
                        state <= I2C_START_2;
                    end
                    I2C_START_2: begin
                        scl <= 1'b1;
                        sda_drive_low <= 1'b1;
                        state <= I2C_START_3;
                    end
                    I2C_START_3: begin
                        scl <= 1'b0;
                        phase <= 2'd0;
                        bit_idx <= 3'd7;
                        state <= I2C_BIT;
                    end
                    I2C_BIT: begin
                        case (phase)
                            2'd0: begin
                                scl <= 1'b0;
                                sda_drive_low <= ~current_tx_byte[bit_idx];
                                phase <= 2'd1;
                            end
                            2'd1: begin
                                scl <= 1'b1;
                                phase <= 2'd2;
                            end
                            2'd2: begin
                                scl <= 1'b1;
                                phase <= 2'd3;
                            end
                            default: begin
                                scl <= 1'b0;
                                phase <= 2'd0;
                                if (bit_idx == 3'd0) begin
                                    state <= I2C_ACK;
                                end else begin
                                    bit_idx <= bit_idx - 1'b1;
                                end
                            end
                        endcase
                    end
                    I2C_ACK: begin
                        case (phase)
                            2'd0: begin
                                scl <= 1'b0;
                                sda_drive_low <= 1'b0;
                                phase <= 2'd1;
                            end
                            2'd1: begin
                                scl <= 1'b1;
                                phase <= 2'd2;
                            end
                            2'd2: begin
                                scl <= 1'b1;
                                phase <= 2'd3;
                            end
                            default: begin
                                scl <= 1'b0;
                                phase <= 2'd0;
                                if (byte_idx == 2'd2) begin
                                    state <= I2C_STOP_1;
                                end else begin
                                    byte_idx <= byte_idx + 1'b1;
                                    bit_idx <= 3'd7;
                                    state <= I2C_BIT;
                                end
                            end
                        endcase
                    end
                    I2C_STOP_1: begin
                        scl <= 1'b0;
                        sda_drive_low <= 1'b1;
                        state <= I2C_STOP_2;
                    end
                    I2C_STOP_2: begin
                        scl <= 1'b1;
                        sda_drive_low <= 1'b1;
                        state <= I2C_STOP_3;
                    end
                    I2C_STOP_3: begin
                        scl <= 1'b1;
                        sda_drive_low <= 1'b0;
                        state <= I2C_FINISH;
                    end
                    I2C_FINISH: begin
                        busy <= 1'b0;
                        done <= 1'b1;
                        state <= I2C_IDLE;
                    end
                    default: begin
                        state <= I2C_IDLE;
                    end
                endcase
            end
        end
    end

endmodule
