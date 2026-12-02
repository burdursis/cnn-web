// Generic, bounded vector operators for the AI64 system. No model topology or
// weights are stored here. Software only moves bytes and supplies commands.
// Operators: exact uint8 -> Q1.7 conversion, bias/ASR/saturation/ReLU,
// signed four-input maximum, and signed argmax with first-index tie breaking.
module ai_ops_core (
    input wire clk, input wire resetn,
    input wire [15:0] s_axi_awaddr, input wire [2:0] s_axi_awprot,
    input wire s_axi_awvalid, output wire s_axi_awready,
    input wire [31:0] s_axi_wdata, input wire [3:0] s_axi_wstrb,
    input wire s_axi_wvalid, output wire s_axi_wready,
    output reg [1:0] s_axi_bresp, output reg s_axi_bvalid, input wire s_axi_bready,
    input wire [15:0] s_axi_araddr, input wire [2:0] s_axi_arprot,
    input wire s_axi_arvalid, output wire s_axi_arready,
    output reg [31:0] s_axi_rdata, output reg [1:0] s_axi_rresp,
    output reg s_axi_rvalid, input wire s_axi_rready
);
    localparam OP_U8_Q17 = 1, OP_AFFINE = 2, OP_MAX4 = 3, OP_ARGMAX = 4;
    reg aw_pending, w_pending;
    reg [15:0] write_address;
    reg [31:0] write_data;
    reg [3:0] write_strobe;
    reg [2:0] opcode;
    reg [10:0] count;
    reg [8:0] configuration;
    reg busy, done, error;
    reg [31:0] cycles;
    reg issuing, operand_valid, prepare_valid, add_valid, shift_valid, writeback_valid;
    reg [9:0] issue_index, operand_index, prepare_index, add_index, shift_index, writeback_index;
    // Forty signed bits cover any INT32 accumulator plus INT8 bias << 0..31.
    // Registers split preparation, addition and variable shift for 100 MHz.
    reg signed [39:0] prepared_accumulator, prepared_bias, biased_sum, shifted_sum;
    reg [7:0] prepared_byte, added_byte, shifted_byte;
    reg [31:0] operand_word, operand_bias_word;
    reg [7:0] calculated_byte;
    reg best_valid;
    reg signed [7:0] best_value;
    reg [9:0] best_index;

    // Input words hold either four raw bytes or one INT32 accumulator.
    // Bias and output bytes are packed little endian into four independent lanes.
    (* ram_style = "block" *) reg [31:0] input_mem [0:255];
    (* ram_style = "distributed" *) reg [31:0] bias_mem [0:63];
    wire [7:0] output_byte [0:3];


    // Accept address and data in either order. A write commits once both are
    // latched, and its response remains pending until the master accepts it.
    wire commit = aw_pending && w_pending && !s_axi_bvalid;
    wire control_write = commit && write_address == 16'h000c && write_strobe == 15;
    wire abort_command = control_write && write_data == 4;
    wire dimensions_valid = count >= 1 && count <= 1024 &&
        opcode >= OP_U8_Q17 && opcode <= OP_ARGMAX &&
        ((opcode != OP_AFFINE && opcode != OP_MAX4) || count <= 256);
    wire start_command = control_write && write_data == 1 && !busy && dimensions_valid;
    assign s_axi_awready = !aw_pending && !s_axi_bvalid;
    assign s_axi_wready = !w_pending && !s_axi_bvalid;
    assign s_axi_arready = !s_axi_rvalid;

    genvar bank;
    generate for (bank = 0; bank < 4; bank = bank + 1) begin : output_banks
        // Static bank selection permits distributed RAM instead of thousands
        // of flip-flops and high-fanout write data nets.
        (* ram_style = "distributed" *) reg [7:0] data [0:255];
        always @(posedge clk)
            if (resetn && busy && writeback_valid && opcode != OP_ARGMAX && !abort_command && writeback_index[1:0] == bank)
                data[writeback_index[9:2]] <= calculated_byte;
        assign output_byte[bank] = data[s_axi_araddr[9:2]];
    end endgenerate

    // This is the exact imported preprocessing rule, not a new scale or an
    // approximate requantizer. Exhaustive tests cover all 256 possible pixels.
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

    // Synchronous operand reads plus calculation/writeback form a bounded
    // pipeline: read, prepare, add, shift, clamp, write. N elements take N+5
    // busy cycles. Each arithmetic stage is registered for the 100 MHz clock.
    always @(posedge clk) begin
        if (busy && issuing) begin
            operand_word <= input_mem[(opcode == OP_U8_Q17 || opcode == OP_ARGMAX) ?
                                      issue_index[9:2] : issue_index[7:0]];
            operand_bias_word <= bias_mem[issue_index[7:2]];
            operand_index <= issue_index;
        end
        if (busy && operand_valid) begin
            prepare_index <= operand_index;
            prepared_accumulator <= {{8{operand_word[31]}},operand_word};
            prepared_bias <= $signed({{32{operand_bias_word[operand_index[1:0]*8+7]}},
                                      operand_bias_word[operand_index[1:0]*8 +: 8]}) <<< configuration[4:0];
            case (opcode)
                OP_U8_Q17: prepared_byte <= u8_q17(operand_word >> (operand_index[1:0]*8));
                OP_MAX4: prepared_byte <= max4(operand_word);
                default: prepared_byte <= operand_word >> (operand_index[1:0]*8);
            endcase
        end
        if (busy && prepare_valid) begin
            add_index <= prepare_index;
            biased_sum <= prepared_accumulator + prepared_bias;
            added_byte <= prepared_byte;
        end
        if (busy && add_valid) begin
            shift_index <= add_index;
            shifted_sum <= biased_sum >>> configuration[4:0];
            shifted_byte <= added_byte;
        end
        if (busy && shift_valid) begin
            writeback_index <= shift_index;
            calculated_byte <= opcode == OP_AFFINE ? clamp_i8(shifted_sum, configuration[8]) : shifted_byte;
        end
        if (commit && !busy && write_strobe == 15 && write_address[1:0] == 0) begin
            if (write_address >= 16'h1000 && write_address < 16'h1400)
                input_mem[write_address[9:2]] <= write_data;
            if (write_address >= 16'h2000 && write_address < 16'h2100)
                bias_mem[write_address[7:2]] <= write_data;
        end
    end

    always @(posedge clk) begin
        if (!resetn) begin
            aw_pending <= 0; w_pending <= 0;
            write_address <= 0; write_data <= 0; write_strobe <= 0;
            s_axi_bvalid <= 0; s_axi_bresp <= 0;
            s_axi_rvalid <= 0; s_axi_rresp <= 0; s_axi_rdata <= 0;
            opcode <= 0; count <= 0; configuration <= 0;
            busy <= 0; done <= 0; error <= 0; cycles <= 0;
            issuing <= 0; operand_valid <= 0; prepare_valid <= 0; add_valid <= 0; shift_valid <= 0; writeback_valid <= 0; issue_index <= 0;
            best_valid <= 0; best_value <= 0; best_index <= 0;
        end else begin
            if (s_axi_awvalid && s_axi_awready) begin aw_pending <= 1; write_address <= s_axi_awaddr; end
            if (s_axi_wvalid && s_axi_wready) begin
                w_pending <= 1; write_data <= s_axi_wdata; write_strobe <= s_axi_wstrb;
            end
            if (s_axi_bvalid && s_axi_bready) s_axi_bvalid <= 0;
            // Configuration stays fixed while busy. Valid bits drain the
            // arithmetic pipeline after the last input has been issued.
            if (busy) begin
                cycles <= cycles + 1;
                operand_valid <= issuing;
                prepare_valid <= operand_valid;
                add_valid <= prepare_valid;
                shift_valid <= add_valid;
                writeback_valid <= shift_valid;
                if (issuing) begin
                    issue_index <= issue_index + 1'b1;
                    if ({1'b0,issue_index} + 1 == count) issuing <= 0;
                end
                if (writeback_valid) begin
                    // Strict signed comparison preserves the first index on
                    // ties, including negative-only vectors.
                    if (opcode == OP_ARGMAX && (!best_valid || $signed(calculated_byte) > best_value)) begin
                        best_valid <= 1; best_value <= $signed(calculated_byte); best_index <= writeback_index;
                    end
                    if ({1'b0,writeback_index} + 1 == count) begin busy <= 0; done <= 1; end
                end
            end
            // ABORT is the sole accepted write while busy. It flushes every
            // valid stage and suppresses a simultaneous output-memory write.
            if (commit) begin
                aw_pending <= 0; w_pending <= 0; s_axi_bvalid <= 1; s_axi_bresp <= 0;
                if (write_address[1:0] != 0 || write_strobe != 15) s_axi_bresp <= 2;
                else if (abort_command) begin
                    busy <= 0; done <= 0; error <= 0;
                    issuing <= 0; operand_valid <= 0; prepare_valid <= 0; add_valid <= 0; shift_valid <= 0; writeback_valid <= 0;
                end else if (busy) s_axi_bresp <= 2;
                else if (control_write) begin
                    if (write_data == 2) begin done <= 0; error <= 0; end
                    else if (start_command) begin
                        busy <= 1; done <= 0; error <= 0; cycles <= 0;
                        issuing <= 1; operand_valid <= 0; prepare_valid <= 0; add_valid <= 0; shift_valid <= 0; writeback_valid <= 0; issue_index <= 0;
                        best_valid <= 0; best_index <= 0; best_value <= 0;
                    end else begin error <= 1; s_axi_bresp <= 2; end
                end else if (write_address == 16'h0014 && write_data >= 1 && write_data <= 4)
                    opcode <= write_data[2:0];
                else if (write_address == 16'h0018 && write_data >= 1 && write_data <= 1024)
                    count <= write_data[10:0];
                else if (write_address == 16'h001c && (write_data & 32'hfffffee0) == 0)
                    configuration <= write_data[8:0];
                else if ((write_address >= 16'h1000 && write_address < 16'h1400) ||
                         (write_address >= 16'h2000 && write_address < 16'h2100)) begin end
                else s_axi_bresp <= 2;
            end
            if (s_axi_rvalid && s_axi_rready) s_axi_rvalid <= 0;
            // Latch read data into the AXI response so backpressure cannot
            // change it. Output scratch is readable only after work completes.
            if (s_axi_arvalid && s_axi_arready) begin
                s_axi_rvalid <= 1; s_axi_rresp <= 0; s_axi_rdata <= 0;
                if (s_axi_araddr[1:0] != 0) s_axi_rresp <= 2;
                else case (s_axi_araddr)
                    16'h0000: s_axi_rdata <= 32'h41494f50; // AIOP
                    16'h0004: s_axi_rdata <= 1; // vector ABI 0.1
                    16'h0008: s_axi_rdata <= 15;
                    16'h0010: s_axi_rdata <= {29'd0,error,done,busy};
                    16'h0014: s_axi_rdata <= {29'd0,opcode};
                    16'h0018: s_axi_rdata <= {21'd0,count};
                    16'h001c: s_axi_rdata <= {23'd0,configuration};
                    16'h0020: s_axi_rdata <= cycles;
                    16'h0024: s_axi_rdata <= {31'd0,error};
                    16'h0028: s_axi_rdata <= {22'd0,best_index};
                    16'h002c: s_axi_rdata <= {{24{best_value[7]}},best_value};
                    16'h0030: s_axi_rdata <= 1024;
                    16'h0034: s_axi_rdata <= 256;
                    default: begin
                        if (s_axi_araddr >= 16'h3000 && s_axi_araddr < 16'h3400 && !busy)
                            s_axi_rdata <= {output_byte[3],output_byte[2],output_byte[1],output_byte[0]};
                        else s_axi_rresp <= 2;
                    end
                endcase
            end
        end
    end
endmodule
