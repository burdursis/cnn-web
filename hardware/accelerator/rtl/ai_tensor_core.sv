// Generic local-tensor engine. Two 4 KiB activation slots remain inside FPGA
// block RAM. Software supplies bounded gather/stride descriptors, never a CNN
// layer controller. MAC results pass directly into the shared exact epilogue.
module ai_tensor_core (
    input wire clk, resetn,
    input wire [15:0] s_axi_awaddr, input wire [2:0] s_axi_awprot,
    input wire s_axi_awvalid, output wire s_axi_awready,
    input wire [31:0] s_axi_wdata, input wire [3:0] s_axi_wstrb,
    input wire s_axi_wvalid, output wire s_axi_wready,
    output reg [1:0] s_axi_bresp, output reg s_axi_bvalid, input wire s_axi_bready,
    input wire [15:0] s_axi_araddr, input wire [2:0] s_axi_arprot,
    input wire s_axi_arvalid, output wire s_axi_arready,
    output reg [31:0] s_axi_rdata, output reg [1:0] s_axi_rresp,
    output reg s_axi_rvalid, input wire s_axi_rready,
    output wire local_lock, output wire local_a_we,
    output reg [10:0] local_a_addr, output reg [31:0] local_a_data,
    output reg [3:0] local_a_strobe, output reg [5:0] local_c_index,
    input wire [31:0] local_c_data, input wire local_busy, local_done,
    input wire [3:0] local_m, local_n, input wire [8:0] local_k
);
    import ai_numeric_pkg::*;
    localparam RAW=1, AFFINE=2, POOL=3, ARGMAX=4, GATHER=5;
    localparam IDLE=0, READ=1, CAPTURE=2, STORE=3, A_WRITE=4,
               C_ADDRESS=5, C_WAIT=6, C_PREPARE=7, ADD=8, SHIFT=9, CLAMP=10, G_ADDRESS=11;
    reg aw_pending, w_pending, memory_pending;
    reg [15:0] write_address;
    reg [31:0] write_data;
    reg [3:0] write_strobe;
    reg [2:0] opcode;
    reg [12:0] count, source, destination, stride;
    reg [8:0] channels, width, bias_base;
    reg [8:0] configuration;
    reg busy, done, error;
    reg command_valid_q;
    reg [31:0] cycles;
    reg [31:0] model_tag;
    reg [3:0] state;
    reg [12:0] cursor;
    reg [16:0] read_address, destination_row;
    reg [12:0] write_byte_address;
    reg [7:0] write_byte;
    wire [31:0] memory_word;
    reg [31:0] pack_word;
    reg [1:0] read_lane, pool_lane;
    reg [3:0] gather_row, affine_row, affine_column;
    reg [8:0] gather_k, pool_channel, pool_x;
    reg [16:0] pool_row, pool_pixel;
    reg finish_after_write;
    reg signed [39:0] accumulator_q, bias_q, sum_q, shifted_q;
    reg signed [7:0] best_value;
    reg [12:0] best_index;

    (* ram_style="distributed" *) reg [12:0] offsets [0:255];
    (* ram_style="distributed" *) reg [12:0] row_base [0:7];
    (* ram_style="distributed" *) reg [31:0] biases [0:63];

    wire commit = aw_pending && w_pending && !s_axi_bvalid;
    wire control = commit && write_address==16'h000c && write_strobe==15;
    wire abort_command = control && write_data==4;
    wire start_request = control && write_data==1;
    wire public_memory_read = s_axi_arvalid && s_axi_arready && !busy &&
        s_axi_araddr>=16'h4000 && s_axi_araddr<16'h6000 && s_axi_araddr[1:0]==0;
    wire public_memory_write = commit && !busy && write_strobe==15 &&
        write_address>=16'h4000 && write_address<16'h6000 && write_address[1:0]==0;
    wire [7:0] sample = memory_word >> (read_lane*8);
    wire [8:0] bias_index = bias_base + affine_column;
    wire [7:0] bias_byte = biases[bias_index[7:2]] >> (bias_index[1:0]*8);
    wire [3:0] last_row = local_m-1'b1;
    wire [16:0] affine_end = {4'd0,destination}+last_row*stride+local_n;
    wire command_valid = count>=1 && count<=4096 && !local_busy &&
        ((opcode==RAW && source+{1'b0,count}<=8192 && destination+{1'b0,count}<=8192 &&
          (source==destination || source[12]!=destination[12])) ||
         (opcode==AFFINE && local_done && count==local_m*local_n &&
          stride>=local_n && bias_base+local_n<=256 &&
          affine_end<=8192) ||
         (opcode==POOL && count<=1024 && channels>=1 && channels<=256 && width>=1 &&
          width<=256 && stride>=2*width*channels && source[12]!=destination[12] &&
          {1'b0,destination}+count<=8192) ||
         (opcode==ARGMAX && {1'b0,source}+count<=8192) ||
         (opcode==GATHER && local_m>=1 && local_m<=8 && local_k>=1 && local_k<=256 &&
          count==local_m*local_k));
    // AXI responses serialize descriptor writes before START. Register the
    // descriptor arithmetic so its multiplication/bounds checks do not fan
    // directly into every command-start/reset flop. Live MAC busy is checked
    // again when START commits; no conflicting command can take ownership.
    always @(posedge clk)
        if(!resetn)command_valid_q<=0;
        else command_valid_q<=command_valid;
    assign s_axi_awready = !aw_pending && !s_axi_bvalid;
    assign s_axi_wready = !w_pending && !s_axi_bvalid;
    assign s_axi_arready = !s_axi_rvalid && !memory_pending;
    assign local_lock = busy;
    // On ABORT's acceptance edge an already scheduled on-chip write may finish.
    // Busy clears on that edge, so no write can follow the response. Scratch
    // is repopulated before reuse; the engine never accesses CPU/DDR buffers.
    // Keeping AXI decode off this high-fanout enable preserves 100 MHz timing.
    assign local_a_we = busy && state==A_WRITE;

    // One read-address mux and one byte-write port per static bank infer
    // four RAMB18 blocks, rather than a multiwrite distributed RAM structure.
    wire ram_read = public_memory_read || (busy && state==READ && read_address<8192);
    wire [10:0] ram_read_index = public_memory_read ? s_axi_araddr[12:2] : read_address[12:2];
    wire ram_write = public_memory_write || (resetn && busy && state==STORE);
    wire [10:0] ram_write_index = public_memory_write ? write_address[12:2] : write_byte_address[12:2];
    wire [31:0] ram_write_data = public_memory_write ? write_data : {4{write_byte}};
    wire [3:0] ram_write_strobe = public_memory_write ? 4'hf : (4'b0001 << write_byte_address[1:0]);
    genvar bank;
    generate for(bank=0;bank<4;bank=bank+1)begin: activation_banks
        (* ram_style="block" *) reg [7:0] data[0:2047];
        reg [7:0] read_q;
        always @(posedge clk)begin
            if(ram_read)read_q<=data[ram_read_index];
            if(ram_write && ram_write_strobe[bank])data[ram_write_index]<=ram_write_data[bank*8 +: 8];
        end
        assign memory_word[bank*8 +: 8]=read_q;
    end endgenerate
    // Address generation follows registered row/K counters in its own stage.
    // This avoids increment/last-element decode -> offset RAM -> adder chaining.
    wire [16:0] gather_address = {4'd0,row_base[gather_row[2:0]]}+offsets[gather_k[7:0]];
    always @(posedge clk) begin
        if (commit && !busy && write_strobe==15 && write_address[1:0]==0) begin
            if (write_address>=16'h1000 && write_address<16'h1400 && write_data<4096)
                offsets[write_address[9:2]] <= write_data[12:0];
            if (write_address>=16'h0080 && write_address<16'h00a0 && write_data<8192)
                row_base[write_address[4:2]] <= write_data[12:0];
            if (write_address>=16'h2000 && write_address<16'h2100)
                biases[write_address[7:2]] <= write_data;
        end
    end

    always @(posedge clk) begin
        if (!resetn) begin
            aw_pending<=0; w_pending<=0; memory_pending<=0;
            s_axi_bvalid<=0; s_axi_bresp<=0; s_axi_rvalid<=0; s_axi_rresp<=0; s_axi_rdata<=0;
            write_address<=0; write_data<=0; write_strobe<=0;
            opcode<=0; count<=0; source<=0; destination<=0; stride<=0;
            channels<=0; width<=0; bias_base<=0; configuration<=0;
            busy<=0; done<=0; error<=0; cycles<=0; state<=IDLE;
            model_tag<=0;
            local_a_addr<=0; local_a_data<=0; local_a_strobe<=0; local_c_index<=0;
            cursor<=0; gather_row<=0; gather_k<=0; affine_row<=0; affine_column<=0;
            best_value<=-128; best_index<=0;
        end else begin
            if (s_axi_awvalid && s_axi_awready) begin aw_pending<=1;write_address<=s_axi_awaddr;end
            if (s_axi_wvalid && s_axi_wready) begin
                w_pending<=1;write_data<=s_axi_wdata;write_strobe<=s_axi_wstrb;
            end
            if (s_axi_bvalid && s_axi_bready) s_axi_bvalid<=0;
            if (s_axi_rvalid && s_axi_rready) s_axi_rvalid<=0;
            if (memory_pending) begin
                memory_pending<=0;s_axi_rdata<=memory_word;s_axi_rvalid<=1;s_axi_rresp<=0;
            end
            if (busy) begin
                cycles<=cycles+1;
                case(state)
                    G_ADDRESS:begin read_address<=gather_address;state<=READ;end
                    READ: begin
                        if (read_address>=8192) begin busy<=0;error<=1;state<=IDLE;end
                        else begin read_lane<=read_address[1:0];state<=CAPTURE;end
                    end
                    CAPTURE: case(opcode)
                        RAW: begin
                            write_byte<=u8_q17(sample);write_byte_address<=destination+cursor;state<=STORE;
                        end
                        GATHER: begin
                            pack_word[gather_k[1:0]*8 +: 8]<=sample;
                            cursor<=cursor+1;
                            if (gather_k[1:0]==3 || gather_k+1==local_k) begin
                                local_a_addr<={gather_row[2:0],gather_k[7:2],2'b00};
                                local_a_data<= (pack_word & ~(32'hff << (gather_k[1:0]*8))) |
                                               ({24'd0,sample} << (gather_k[1:0]*8));
                                local_a_strobe<= (5'd1 << (gather_k[1:0]+1))-1;
                                finish_after_write<=cursor+1==count;state<=A_WRITE;
                            end else state<=G_ADDRESS;
                            if (gather_k+1==local_k) begin
                                gather_k<=0;gather_row<=gather_row+1;
                            end else begin
                                gather_k<=gather_k+1;
                            end
                        end
                        POOL: begin
                            pack_word[pool_lane*8 +: 8]<=sample;
                            pool_lane<=pool_lane+1;
                            case(pool_lane)
                                0:read_address<=pool_pixel+pool_channel+channels;
                                1:read_address<=pool_pixel+pool_channel+stride;
                                2:read_address<=pool_pixel+pool_channel+stride+channels;
                                3:begin
                                    write_byte<=max4({sample,pack_word[23:0]});
                                    write_byte_address<=destination+cursor;state<=STORE;
                                end
                            endcase
                            if(pool_lane!=3)state<=READ;
                        end
                        ARGMAX: begin
                            if(cursor==0 || $signed(sample)>best_value)begin best_value<=$signed(sample);best_index<=cursor;end
                            if(cursor+1==count)begin busy<=0;done<=1;state<=IDLE;end
                            else begin cursor<=cursor+1;read_address<=read_address+1;state<=READ;end
                        end
                        default:begin busy<=0;error<=1;state<=IDLE;end
                    endcase
                    A_WRITE: if(finish_after_write)begin busy<=0;done<=1;state<=IDLE;end else state<=G_ADDRESS;
                    C_ADDRESS:begin local_c_index<={affine_row[2:0],affine_column[2:0]};state<=C_WAIT;end
                    C_WAIT:state<=C_PREPARE;
                    C_PREPARE:begin
                        accumulator_q<={{8{local_c_data[31]}},local_c_data};
                        bias_q<=$signed({{32{bias_byte[7]}},bias_byte}) <<< configuration[4:0];state<=ADD;
                    end
                    ADD:begin sum_q<=accumulator_q+bias_q;state<=SHIFT;end
                    SHIFT:begin shifted_q<=sum_q >>> configuration[4:0];state<=CLAMP;end
                    CLAMP:begin
                        write_byte<=clamp_i8(shifted_q,configuration[8]);
                        write_byte_address<=destination_row+affine_column;state<=STORE;
                    end
                    STORE:begin
                        if(cursor+1==count)begin busy<=0;done<=1;state<=IDLE;end
                        else begin
                            cursor<=cursor+1;
                            if(opcode==AFFINE)begin
                                if(affine_column+1==local_n)begin
                                    affine_column<=0;affine_row<=affine_row+1;destination_row<=destination_row+stride;
                                end else affine_column<=affine_column+1;
                                state<=C_ADDRESS;
                            end else if(opcode==RAW)begin read_address<=read_address+1;state<=READ;end
                            else begin
                                if(pool_channel+1<channels)begin
                                    pool_channel<=pool_channel+1;read_address<=pool_pixel+pool_channel+1;
                                end else begin
                                    pool_channel<=0;
                                    if(pool_x+1<width)begin
                                        pool_x<=pool_x+1;pool_pixel<=pool_pixel+2*channels;read_address<=pool_pixel+2*channels;
                                    end else begin
                                        pool_x<=0;pool_row<=pool_row+2*stride;pool_pixel<=pool_row+2*stride;read_address<=pool_row+2*stride;
                                    end
                                end
                                state<=READ;
                            end
                        end
                    end
                    default:begin busy<=0;error<=1;state<=IDLE;end
                endcase
            end
            // AW/W are independently latched. Busy rejects CPU mutation; abort
            // flushes the controller before HTTP storage can be released.
            if (commit) begin
                aw_pending<=0;w_pending<=0;s_axi_bvalid<=1;s_axi_bresp<=0;
                if(write_address[1:0]!=0 || write_strobe!=15)s_axi_bresp<=2;
                else if(abort_command)begin busy<=0;done<=0;error<=0;state<=IDLE;end
                else if(busy)s_axi_bresp<=2;
                else if(control)begin
                    if(write_data==2)begin done<=0;error<=0;end
                    else if(start_request && command_valid_q && !local_busy)begin
                        busy<=1;done<=0;error<=0;cycles<=0;cursor<=0;read_address<=source;
                        destination_row<=destination;affine_row<=0;affine_column<=0;
                        gather_row<=0;gather_k<=0;pack_word<=0;pool_lane<=0;
                        pool_channel<=0;pool_x<=0;pool_row<=source;pool_pixel<=source;
                        best_index<=0;best_value<=-128;
                        if(opcode==AFFINE)state<=C_ADDRESS;
                        else if(opcode==GATHER)state<=G_ADDRESS;else state<=READ;
                    end else begin error<=1;s_axi_bresp<=2;end
                end else case(write_address)
                    'h4c:model_tag<=write_data;
                    'h14:if(write_data>=1 && write_data<=5)opcode<=write_data[2:0];else s_axi_bresp<=2;
                    'h18:if(write_data>=1 && write_data<=4096)count<=write_data[12:0];else s_axi_bresp<=2;
                    'h1c:if((write_data & 32'hfffffee0)==0)configuration<=write_data[8:0];else s_axi_bresp<=2;
                    'h30:if(write_data<8192)source<=write_data[12:0];else s_axi_bresp<=2;
                    'h34:if(write_data<8192)destination<=write_data[12:0];else s_axi_bresp<=2;
                    'h38:if(write_data<=4096)stride<=write_data[12:0];else s_axi_bresp<=2;
                    'h3c:if(write_data<256)bias_base<=write_data[8:0];else s_axi_bresp<=2;
                    'h40:if(write_data>=1 && write_data<=256)channels<=write_data[8:0];else s_axi_bresp<=2;
                    'h44:if(write_data>=1 && write_data<=256)width<=write_data[8:0];else s_axi_bresp<=2;
                    default:begin
                        if(write_address>='h1000 && write_address<'h1400 && write_data<4096)begin end
                        else if(write_address>='h80 && write_address<'ha0 && write_data<8192)begin end
                        else if(write_address>='h2000 && write_address<'h2100)begin model_tag<=0;end
                        else if(public_memory_write)begin end
                        else s_axi_bresp<=2;
                    end
                endcase
            end
            if(s_axi_arvalid && s_axi_arready)begin
                s_axi_rvalid<=1;s_axi_rresp<=0;s_axi_rdata<=0;
                if(s_axi_araddr[1:0]!=0)s_axi_rresp<=2;
                else case(s_axi_araddr)
                    'h00:s_axi_rdata<=32'h4149544d; // AITM, local tensor ABI 0.2
                    'h04:s_axi_rdata<=2;
                    'h08:s_axi_rdata<=63;
                    'h10:s_axi_rdata<={29'd0,error,done,busy};
                    'h14:s_axi_rdata<=opcode;
                    'h18:s_axi_rdata<=count;
                    'h1c:s_axi_rdata<=configuration;
                    'h20:s_axi_rdata<=cycles;
                    'h24:s_axi_rdata<=error;
                    'h28:s_axi_rdata<=best_index;
                    'h2c:s_axi_rdata<={{24{best_value[7]}},best_value};
                    'h30:s_axi_rdata<=source;
                    'h34:s_axi_rdata<=destination;
                    'h38:s_axi_rdata<=stride;
                    'h3c:s_axi_rdata<=bias_base;
                    'h40:s_axi_rdata<=channels;
                    'h44:s_axi_rdata<=width;
                    'h48:s_axi_rdata<=8192;
                    'h4c:s_axi_rdata<=model_tag;
                    default:if(public_memory_read)begin memory_pending<=1;s_axi_rvalid<=0;end else s_axi_rresp<=2;
                endcase
            end
        end
    end
endmodule
