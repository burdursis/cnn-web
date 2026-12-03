// Module: Model-independent signed INT8 outer-product tile. AXI moves operands/results; fixed-cycle MAC control contains no CNN layer sequencing.
// Generic 8x8 INT8 outer-product MAC tile. ABI 0.2, resident model RAM.
// No model weights, image dimensions, layer order or class count in this RTL.
// Data path: CPU -> A/B banks -> registered operands -> 64 MACs -> C registers.
// Software supplies M/N/K. Bias, quantization, and pooling are outside this core.
module ai_tile_core (
    (* X_INTERFACE_PARAMETER = "XIL_INTERFACENAME CLK, ASSOCIATED_BUSIF S_AXI, ASSOCIATED_RESET resetn, FREQ_HZ 100000000" *)
    (* X_INTERFACE_INFO = "xilinx.com:signal:clock:1.0 CLK CLK" *) input wire clk,
    (* X_INTERFACE_PARAMETER = "XIL_INTERFACENAME RST, POLARITY ACTIVE_LOW" *)
    (* X_INTERFACE_INFO = "xilinx.com:signal:reset:1.0 RST RST" *) input wire resetn,
    (* X_INTERFACE_PARAMETER = "XIL_INTERFACENAME S_AXI, PROTOCOL AXI4LITE, ADDR_WIDTH 16, DATA_WIDTH 32, FREQ_HZ 100000000" *)
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 S_AXI AWADDR" *) input wire [15:0] s_axi_awaddr,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 S_AXI AWPROT" *) input wire [2:0] s_axi_awprot,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 S_AXI AWVALID" *) input wire s_axi_awvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 S_AXI AWREADY" *) output wire s_axi_awready,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 S_AXI WDATA" *) input wire [31:0] s_axi_wdata,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 S_AXI WSTRB" *) input wire [3:0] s_axi_wstrb,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 S_AXI WVALID" *) input wire s_axi_wvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 S_AXI WREADY" *) output wire s_axi_wready,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 S_AXI BRESP" *) output reg [1:0] s_axi_bresp,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 S_AXI BVALID" *) output reg s_axi_bvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 S_AXI BREADY" *) input wire s_axi_bready,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 S_AXI ARADDR" *) input wire [15:0] s_axi_araddr,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 S_AXI ARPROT" *) input wire [2:0] s_axi_arprot,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 S_AXI ARVALID" *) input wire s_axi_arvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 S_AXI ARREADY" *) output wire s_axi_arready,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 S_AXI RDATA" *) output reg [31:0] s_axi_rdata,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 S_AXI RRESP" *) output reg [1:0] s_axi_rresp,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 S_AXI RVALID" *) output reg s_axi_rvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 S_AXI RREADY" *) input wire s_axi_rready,
    input wire local_lock, input wire local_a_we,
    input wire [10:0] local_a_addr, input wire [31:0] local_a_data,
    input wire [3:0] local_a_strobe, input wire [5:0] local_c_index,
    output reg [31:0] local_c_data, output wire local_busy, output wire local_done,
    output wire [3:0] local_m, output wire [3:0] local_n, output wire [8:0] local_k
);
    // The local tensor controller owns the scratch/result ports while locked.
    // CPU ABORT remains accepted. C reads are registered to break the 64:1 mux.
    reg aw_pending, w_pending;
    // AXI-Lite address and data channels need not arrive on the same clock cycle.
    reg [15:0] write_address;
    reg [31:0] write_data;
    reg [3:0] write_strobe;
    reg [3:0] m, n;
    reg [8:0] k;
    reg [7:0] index_k;
    reg busy, done, error;
    reg issuing, operand_valid;
    reg [31:0] cycles, error_code;
    reg [15:0] model_source;
    reg [31:0] model_tag;
    reg loading, load_store;
    reg [13:0] load_address;
    reg [3:0] load_bank;
    reg [5:0] load_word;
    reg [6:0] load_words;
    // Separate from B scratch: a synchronous model read feeds one B word/2 clocks.
    (* ram_style = "block" *) reg [31:0] model_mem [0:12287];
    reg [31:0] model_data_q;
    assign local_busy = busy;
    assign local_done = done;
    assign local_m = m; assign local_n = n; assign local_k = k;

    wire write_commit = aw_pending && w_pending && !s_axi_bvalid;
    wire control_write = write_commit && write_address == 16'h000c && write_strobe == 4'hf;
    wire abort_command = control_write && write_data == 4;
    wire start_command = control_write && write_data == 1 && !busy && !local_lock && m >= 1 && m <= 8 && n >= 1 && n <= 8 && k >= 1 && k <= 256;
    wire [16:0] model_end = {1'b0,model_source} + n * ((({8'd0,k}+3) >> 2) << 2);
    wire load_command = control_write && write_data == 8 && !busy && !local_lock &&
        model_tag != 0 && n >= 1 && n <= 8 && k >= 1 && k <= 256 && model_end <= 49152;
    wire model_write = resetn && write_commit && !busy && !local_lock &&
        write_address >= 16'h4000 && write_address[1:0] == 0 && write_strobe == 15;
    assign s_axi_awready = !aw_pending && !s_axi_bvalid;
    assign s_axi_wready = !w_pending && !s_axi_bvalid;
    assign s_axi_arready = !s_axi_rvalid;

    always @(posedge clk) begin
        if (model_write) model_mem[write_address[15:2]-14'h1000] <= write_data;
        if (busy && loading && !load_store) model_data_q <= model_mem[load_address];
    end

    (* ram_style = "distributed" *) reg [31:0] a_mem [0:7][0:63];
    (* ram_style = "distributed" *) reg [31:0] b_mem [0:7][0:63];
    wire signed [7:0] a_value [0:7];
    wire signed [7:0] b_value [0:7];
    reg signed [7:0] a_q [0:7];
    reg signed [7:0] b_q [0:7];
    wire signed [31:0] result [0:63];
    genvar row, column;
    generate
        // Select one INT8 value per bank. Broadcast A along rows and B along columns.
        for (row = 0; row < 8; row = row + 1) begin : banks
            assign a_value[row] = a_mem[row][index_k[7:2]] >> (index_k[1:0]*8);
            assign b_value[row] = b_mem[row][index_k[7:2]] >> (index_k[1:0]*8);
            always @(posedge clk) begin
                if (busy && issuing) begin
                    a_q[row] <= a_value[row]; b_q[row] <= b_value[row];
                end
                if (busy && loading && load_store && load_bank == row)
                    b_mem[row][load_word] <= model_data_q;
                else if (write_commit && !busy && !local_lock && write_address[15:8] == (16'h2000 + row*256) >> 8 && write_address[1:0] == 0)
                    for (integer lane = 0; lane < 4; lane = lane + 1)
                        if (write_strobe[lane]) b_mem[row][write_address[7:2]][lane*8 +: 8] <= write_data[lane*8 +: 8];
            end
            // A has one physical write port. Arbitrate its address/data before
            // the RAM, rather than describing two unrelated procedural writers.
            wire private_write = resetn && local_a_we && !busy && local_a_addr[10:8] == row;
            wire public_write = write_commit && !busy && !local_lock &&
                write_address[15:8] == (16'h1000 + row*256) >> 8 && write_address[1:0] == 0;
            wire [5:0] a_write_index = private_write ? local_a_addr[7:2] : write_address[7:2];
            wire [31:0] a_write_data = private_write ? local_a_data : write_data;
            wire [3:0] a_write_strobe = private_write ? local_a_strobe : write_strobe;
            always @(posedge clk)
                if (private_write || public_write)
                    for (integer lane = 0; lane < 4; lane = lane + 1)
                        if (a_write_strobe[lane])
                            a_mem[row][a_write_index][lane*8 +: 8] <= a_write_data[lane*8 +: 8];
            for (column = 0; column < 8; column = column + 1) begin : pe
                // Each processing element performs signed INT8 multiplication and INT32 accumulation only.
                // START clears the previous C tile. Masked tail lanes do not accumulate.
                (* use_dsp = "yes" *) reg signed [31:0] accumulator;
                wire signed [15:0] product = a_q[row] * b_q[column];
                always @(posedge clk) begin
                    if (!resetn || start_command || abort_command) accumulator <= 0;
                    else if (busy && operand_valid && row < m && column < n)
                        accumulator <= accumulator + {{16{product[15]}}, product};
                end
                assign result[row*8+column] = accumulator;
            end
        end
    endgenerate

    always @(posedge clk) local_c_data <= result[local_c_index];

    always @(posedge clk) begin
        if (!resetn) begin
            aw_pending <= 0; w_pending <= 0;
            write_address <= 0; write_data <= 0; write_strobe <= 0;
            s_axi_bvalid <= 0; s_axi_bresp <= 0;
            s_axi_rvalid <= 0; s_axi_rresp <= 0; s_axi_rdata <= 0;
            m <= 0; n <= 0; k <= 0; index_k <= 0;
            busy <= 0; done <= 0; error <= 0; cycles <= 0; error_code <= 0;
            issuing <= 0; operand_valid <= 0;
            model_source <= 0; model_tag <= 0; loading <= 0; load_store <= 0;
            load_address <= 0; load_bank <= 0; load_word <= 0; load_words <= 0;
        end else begin
            if (s_axi_awvalid && s_axi_awready) begin
                aw_pending <= 1; write_address <= s_axi_awaddr;
            end
            if (s_axi_wvalid && s_axi_wready) begin
                w_pending <= 1; write_data <= s_axi_wdata; write_strobe <= s_axi_wstrb;
            end
            if (s_axi_bvalid && s_axi_bready) s_axi_bvalid <= 0;
            if (busy) begin
                cycles <= cycles + 1;
                if (loading) begin
                    load_store <= !load_store;
                    if (load_store) begin
                        load_address <= load_address + 1;
                        if ({1'b0,load_word} + 1 == load_words) begin
                            load_word <= 0; load_bank <= load_bank + 1;
                            if (load_bank + 1 == n) begin busy <= 0; done <= 1; loading <= 0; end
                        end else load_word <= load_word + 1;
                    end
                end else begin
                    // One operand-register stage then K products: K+1 busy clocks.
                    operand_valid <= issuing;
                    if (issuing) begin
                        index_k <= index_k + 1;
                        if ({1'b0,index_k} + 1 == k) issuing <= 0;
                    end
                    if (!issuing) begin busy <= 0; done <= 1; end
                end
            end
            if (write_commit) begin
                aw_pending <= 0; w_pending <= 0; s_axi_bvalid <= 1; s_axi_bresp <= 0;
                if (write_address[1:0] != 0) s_axi_bresp <= 2;
                else if (control_write && write_data == 4) begin
                    busy <= 0; done <= 0; error <= 0; error_code <= 0;
                    issuing <= 0; operand_valid <= 0; loading <= 0; load_store <= 0;
                end else if (busy || local_lock) s_axi_bresp <= 2;
                else if (write_address == 16'h000c && write_strobe == 15) begin
                    if (write_data == 2) begin done <= 0; error <= 0; error_code <= 0; end
                    else if (start_command) begin
                        busy <= 1; done <= 0; error <= 0; error_code <= 0; index_k <= 0; cycles <= 0;
                        issuing <= 1; operand_valid <= 0; loading <= 0;
                    end else if (load_command) begin
                        busy <= 1; done <= 0; error <= 0; error_code <= 0; cycles <= 0;
                        issuing <= 0; operand_valid <= 0; loading <= 1; load_store <= 0;
                        load_address <= model_source[15:2]; load_bank <= 0; load_word <= 0;
                        load_words <= ({1'b0,k}+3) >> 2;
                    end else begin error <= 1; error_code <= 1; s_axi_bresp <= 2; end
                end else if (write_address == 16'h0014 && write_strobe == 15 && write_data >= 1 && write_data <= 8) m <= write_data[3:0];
                else if (write_address == 16'h0018 && write_strobe == 15 && write_data >= 1 && write_data <= 8) n <= write_data[3:0];
                else if (write_address == 16'h001c && write_strobe == 15 && write_data >= 1 && write_data <= 256) k <= write_data[8:0];
                else if (write_address == 16'h0038 && write_strobe == 15 && write_data < 49152 && write_data[1:0] == 0)
                    model_source <= write_data[15:0];
                else if (write_address == 16'h003c && write_strobe == 15) model_tag <= write_data;
                else if (model_write) model_tag <= 0;
                else if ((write_address >= 16'h1000 && write_address < 16'h1800) ||
                         (write_address >= 16'h2000 && write_address < 16'h2800)) begin end
                else s_axi_bresp <= 2;
            end
            if (s_axi_rvalid && s_axi_rready) s_axi_rvalid <= 0;
            if (s_axi_arvalid && s_axi_arready) begin
                s_axi_rvalid <= 1; s_axi_rresp <= 0; s_axi_rdata <= 0;
                if (s_axi_araddr[1:0] != 0) s_axi_rresp <= 2;
                else case (s_axi_araddr)
                    16'h0000: s_axi_rdata <= 32'h41493634; // AI64
                    16'h0004: s_axi_rdata <= 32'h00000002; // ABI 0.2
                    16'h0008: s_axi_rdata <= 7; // GEMM, PIO, resident model; no DMA
                    16'h0010: s_axi_rdata <= {29'd0,error,done,busy};
                    16'h0014: s_axi_rdata <= {28'd0,m};
                    16'h0018: s_axi_rdata <= {28'd0,n};
                    16'h001c: s_axi_rdata <= {23'd0,k};
                    16'h0020: s_axi_rdata <= cycles;
                    16'h0024: s_axi_rdata <= error_code;
                    16'h0028: s_axi_rdata <= 64;
                    16'h002c: s_axi_rdata <= 32'h00080008;
                    16'h0030: s_axi_rdata <= 256;
                    16'h0034: s_axi_rdata <= 4096;
                    16'h0038: s_axi_rdata <= model_source;
                    16'h003c: s_axi_rdata <= model_tag;
                    16'h0040: s_axi_rdata <= 49152;
                    default: begin
                        if (s_axi_araddr >= 16'h3000 && s_axi_araddr < 16'h3100 && !busy && !local_lock)
                            s_axi_rdata <= result[s_axi_araddr[7:2]];
                        else s_axi_rresp <= 2;
                    end
                endcase
            end
        end
    end
endmodule
