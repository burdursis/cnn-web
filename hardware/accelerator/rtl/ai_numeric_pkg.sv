// Shared exact integer operators. No model weights or layer sequencing.
package ai_numeric_pkg;
    function automatic [7:0] u8_q17(input [7:0] pixel);
        begin
            // Exact identity for every uint8 input, not an approximation:
            // p=2*k+r, r in {0,1}; 127*p+127 = 255*k + 127*(r+1)-k.
            // The remainder is 0..254, so floor((127*p+127)/255)=k=p>>1.
            u8_q17 = {1'b0,pixel[7:1]};
        end
    endfunction

    function automatic [7:0] clamp_i8(input signed [39:0] shifted, input relu);
        begin
            if (shifted > 40'sd127) clamp_i8 = 8'd127;
            else if (shifted < -40'sd128) clamp_i8 = relu ? 8'd0 : 8'h80;
            else if (relu && shifted < 0) clamp_i8 = 0;
            else clamp_i8 = shifted[7:0];
        end
    endfunction

    function automatic [7:0] max4(input [31:0] samples);
        reg signed [7:0] first_pair, second_pair;
        begin
            first_pair = $signed(samples[7:0]) > $signed(samples[15:8]) ? samples[7:0] : samples[15:8];
            second_pair = $signed(samples[23:16]) > $signed(samples[31:24]) ? samples[23:16] : samples[31:24];
            max4 = first_pair > second_pair ? first_pair : second_pair;
        end
    endfunction
endpackage
