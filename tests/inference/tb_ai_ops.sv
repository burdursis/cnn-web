// Purpose: Deterministic vector-operator checks: exact conversion, signed affine/clamp,
// pooling, argmax, AXI channel ordering, response stalls and cancellation.
`timescale 1ns/1ps
module tb_ai_ops;
    reg clk=0; always #5 clk=~clk;
    reg resetn=0;
    reg [15:0] awaddr=0, araddr=0;
    reg awvalid=0,wvalid=0,bready=0,arvalid=0,rready=0;
    reg [31:0] wdata=0; reg [3:0] wstrb=15;
    wire awready,wready,bvalid,arready,rvalid;
    wire [1:0] bresp,rresp; wire [31:0] rdata;
    ai_ops_axi dut(.clk(clk),.resetn(resetn),
        .s_axi_awaddr(awaddr),.s_axi_awprot(3'd0),.s_axi_awvalid(awvalid),.s_axi_awready(awready),
        .s_axi_wdata(wdata),.s_axi_wstrb(wstrb),.s_axi_wvalid(wvalid),.s_axi_wready(wready),
        .s_axi_bresp(bresp),.s_axi_bvalid(bvalid),.s_axi_bready(bready),
        .s_axi_araddr(araddr),.s_axi_arprot(3'd0),.s_axi_arvalid(arvalid),.s_axi_arready(arready),
        .s_axi_rdata(rdata),.s_axi_rresp(rresp),.s_axi_rvalid(rvalid),.s_axi_rready(rready));
    integer transactions=0;
    task automatic write_word(input [15:0] addr,input [31:0] data,input [3:0] strobe,input [1:0] expected);
        begin
            // Alternate AW-first and W-first, with independent backpressure.
            @(negedge clk); awaddr=addr;wdata=data;wstrb=strobe;
            if (transactions%2==0) begin
                awvalid=1; do @(posedge clk); while(!awready);
                @(negedge clk);awvalid=0; repeat(2) @(negedge clk);
                wvalid=1;do @(posedge clk);while(!wready);@(negedge clk);wvalid=0;
            end else begin
                wvalid=1;do @(posedge clk);while(!wready);@(negedge clk);wvalid=0;
                repeat(2) @(negedge clk);
                awvalid=1;do @(posedge clk);while(!awready);@(negedge clk);awvalid=0;
            end
            wait(bvalid);repeat(2) @(negedge clk);
            if (!bvalid || bresp!==expected) $fatal(1,"write response addr=%h got=%h expected=%h",addr,bresp,expected);
            bready=1;@(posedge clk);@(negedge clk);bready=0;transactions=transactions+1;
        end
    endtask
    task automatic read_word(input [15:0] addr,output [31:0] value,input [1:0] expected);
        reg [31:0] held;
        begin
            @(negedge clk);araddr=addr;arvalid=1;
            do @(posedge clk);while(!arready);
            @(negedge clk);arvalid=0;wait(rvalid);held=rdata;
            repeat(2) @(negedge clk);
            if (!rvalid || rresp!==expected || rdata!==held) $fatal(1,"read response addr=%h",addr);
            value=rdata;rready=1;@(posedge clk);@(negedge clk);rready=0;
        end
    endtask

    task automatic execute(input integer op,input integer count,input integer config_word);
        reg[31:0] status,value;
        integer tries;
        begin
            write_word('h14,op,15,0);write_word('h18,count,15,0);write_word('h1c,config_word,15,0);
            write_word('hc,1,15,0);
            if(count==1024) begin
                write_word('h1000,'hdeadbeef,15,2);
                read_word('h3000,value,2);
            end
            status=0;tries=0;
            while((status&2)==0 && tries<1000) begin read_word('h10,status,0);tries=tries+1;end
            if(tries==1000 || (status&5)!=0) $fatal(1,"operator completion %h",status);
            read_word('h20,value,0);
            if(value!=count+5) $fatal(1,"operator cycles op=%0d got=%0d expected=%0d",op,value,count+5);
        end
    endtask
    reg[31:0] value,packed_word;
    integer i,j,pixel,expected,actual,seed,shift,rectify,count,sample,bias;
    reg signed[31:0] accumulators[0:255];
    reg signed[7:0] biases[0:255];
    reg signed[63:0] wide,scaled;
    initial begin
        #100;@(negedge clk);resetn=1;
        read_word(0,value,0);if(value!='h41494f50) $fatal;
        read_word(4,value,0);if(value!=1) $fatal;
        read_word(8,value,0);if(value!=15) $fatal;
        write_word('hc,1,15,2);write_word('hc,2,15,0);
        write_word('h14,5,15,2);write_word('h18,1025,15,2);
        write_word('h1c,'h20,15,2);write_word('h1000,1,1,2);
        read_word('h1000,value,2);read_word('hffff,value,2);
        // Exhaust all 256 raw pixels, repeated to cover the full 1,024-byte input.
        for(i=0;i<256;i=i+1) begin
            packed_word=0;
            for(j=0;j<4;j=j+1) packed_word=packed_word|(((i*4+j)%256)<<(j*8));
            write_word('h1000+i*4,packed_word,15,0);
        end
        execute(1,1024,0);
        for(i=0;i<256;i=i+1) begin
            read_word('h3000+i*4,value,0);
            for(j=0;j<4;j=j+1) begin
                pixel=(i*4+j)%256;expected=(127*pixel+127)/255;actual=(value>>(j*8))&255;
                if(actual!=expected) $fatal(1,"input quantization pixel=%0d got=%0d expected=%0d",pixel,actual,expected);
            end
        end
        // Full signed accumulator range, negative floor boundaries and INT8 clamps.
        for(shift=0;shift<=31;shift=shift+1) begin
            for(rectify=0;rectify<2;rectify=rectify+1) begin
                for(i=0;i<17;i=i+1) begin
                    case(i%8)
                        0: accumulators[i]=-129;
                        1: accumulators[i]=-1;
                        2: accumulators[i]=-128;
                        3: accumulators[i]=32'h7fffffff;
                        4: accumulators[i]=32'h80000000;
                        5: accumulators[i]=16256;
                        6: accumulators[i]=16384;
                        7: accumulators[i]=0;
                    endcase
                    biases[i]=(i*19)%256-128;
                    write_word('h1000+i*4,accumulators[i],15,0);
                end
                for(i=0;i<17;i=i+4) begin
                    packed_word=0;
                    for(j=0;j<4 && i+j<17;j=j+1) packed_word=packed_word|((biases[i+j]&255)<<(j*8));
                    write_word('h2000+i,packed_word,15,0);
                end
                execute(2,17,shift|(rectify<<8));
                for(i=0;i<17;i=i+1) begin
                    if(i%4==0) read_word('h3000+(i/4)*4,value,0);
                    wide=accumulators[i];bias=biases[i];wide=wide+($signed({{32{bias[31]}},bias})<<<shift);
                    scaled=wide>>>shift;
                    if(scaled>127)expected=127;else if(scaled< -128)expected=-128;else expected=scaled;
                    if(rectify && expected<0)expected=0;
                    actual=(value>>((i%4)*8))&255;if(actual>=128)actual=actual-256;
                    if(actual!=expected)$fatal(1,"affine i=%0d shift=%0d relu=%0d got=%0d expected=%0d",i,shift,rectify,actual,expected);
                end
            end
        end
        // Signed max must work for negative-only windows and partial final output words.
        for(i=0;i<255;i=i+1) begin
            packed_word=0;
            for(j=0;j<4;j=j+1)packed_word=packed_word|((((i*13+j*31)%256)-128)&255)<<(j*8);
            write_word('h1000+i*4,packed_word,15,0);
        end
        execute(3,255,0);
        for(i=0;i<255;i=i+1)begin
            expected=-128;
            for(j=0;j<4;j=j+1)begin sample=((i*13+j*31)%256)-128;if(sample>expected)expected=sample;end
            if(i%4==0)read_word('h3000+(i/4)*4,value,0);
            actual=(value>>((i%4)*8))&255;if(actual>=128)actual=actual-256;
            if(actual!=expected)$fatal(1,"signed pooling");
        end
        // First equal maximum wins; negative logits are compared as signed values.
        write_word('h1000,'h7f80fffe,15,0);write_word('h1004,'h7f00017f,15,0);
        execute(4,8,0);read_word('h28,value,0);if(value!=3)$fatal(1,"argmax tie");
        read_word('h2c,value,0);if(value!=127)$fatal(1,"argmax value");
        write_word('h1000,'h80808080,15,0);execute(4,4,0);
        read_word('h28,value,0);if(value!=0)$fatal(1,"all-negative argmax tie");
        write_word('h14,2,15,0);write_word('h18,257,15,0);write_word('hc,1,15,2);
        write_word('hc,2,15,0);
        write_word('h14,1,15,0);write_word('h18,1024,15,0);write_word('hc,1,15,0);
        write_word('hc,4,15,0);read_word('h10,value,0);if(value!=0)$fatal(1,"operator abort");
        write_word('h1000,255,15,0);execute(1,1,0);read_word('h3000,value,0);
        if((value&255)!=127)$fatal(1,"operator restart");
        $display("AIOP RTL PASS: exhaustive pixels, signed epilogues, all shifts, pooling, argmax, AXI and abort");
        $finish;
    end
    initial begin #30000000;$fatal(1,"operator test timeout");end
endmodule
