// Integrated RTL replay of the production scheduler plus all supplied golden
// intermediate bytes. Test-only RAM reads verify tensors without CPU copies in
// production. The MAC and local tensor engines use real split AXI channels.
`timescale 1ns/1ps
module tb_ai_tensor;
    reg clk=0;always #5 clk=~clk;
    reg resetn=0,target=0;
    reg [15:0] awaddr=0,araddr=0;
    reg awvalid=0,wvalid=0,bready=0,arvalid=0,rready=0;
    reg [31:0] wdata=0;reg [3:0] wstrb=15;
    wire [1:0] awreadys,wreadys,bvalids,arreadys,rvalids;
    wire [1:0] bresps[0:1],rresps[0:1];wire [31:0] rdatas[0:1];
    wire awready=awreadys[target],wready=wreadys[target],bvalid=bvalids[target];
    wire arready=arreadys[target],rvalid=rvalids[target];
    wire [1:0] bresp=bresps[target],rresp=rresps[target];wire [31:0] rdata=rdatas[target];
    wire local_lock,local_a_we,local_busy,local_done;
    wire [10:0] local_a_addr;wire [31:0] local_a_data,local_c_data;
    wire [3:0] local_a_strobe,local_m,local_n;wire [5:0] local_c_index;wire [8:0] local_k;
    ai_tile_axi unit_0(.clk(clk),.resetn(resetn),
        .s_axi_awaddr(awaddr),.s_axi_awprot(3'd0),.s_axi_awvalid(awvalid && target==0),.s_axi_awready(awreadys[0]),
        .s_axi_wdata(wdata),.s_axi_wstrb(wstrb),.s_axi_wvalid(wvalid && target==0),.s_axi_wready(wreadys[0]),
        .s_axi_bresp(bresps[0]),.s_axi_bvalid(bvalids[0]),.s_axi_bready(bready && target==0),
        .s_axi_araddr(araddr),.s_axi_arprot(3'd0),.s_axi_arvalid(arvalid && target==0),.s_axi_arready(arreadys[0]),
        .s_axi_rdata(rdatas[0]),.s_axi_rresp(rresps[0]),.s_axi_rvalid(rvalids[0]),.s_axi_rready(rready && target==0),
        .local_lock(local_lock),.local_a_we(local_a_we),.local_a_addr(local_a_addr),
        .local_a_data(local_a_data),.local_a_strobe(local_a_strobe),.local_c_index(local_c_index),
        .local_c_data(local_c_data),.local_busy(local_busy),.local_done(local_done),
        .local_m(local_m),.local_n(local_n),.local_k(local_k));
    ai_tensor_axi unit_1(.clk(clk),.resetn(resetn),
        .s_axi_awaddr(awaddr),.s_axi_awprot(3'd0),.s_axi_awvalid(awvalid && target==1),.s_axi_awready(awreadys[1]),
        .s_axi_wdata(wdata),.s_axi_wstrb(wstrb),.s_axi_wvalid(wvalid && target==1),.s_axi_wready(wreadys[1]),
        .s_axi_bresp(bresps[1]),.s_axi_bvalid(bvalids[1]),.s_axi_bready(bready && target==1),
        .s_axi_araddr(araddr),.s_axi_arprot(3'd0),.s_axi_arvalid(arvalid && target==1),.s_axi_arready(arreadys[1]),
        .s_axi_rdata(rdatas[1]),.s_axi_rresp(rresps[1]),.s_axi_rvalid(rvalids[1]),.s_axi_rready(rready && target==1),
        .local_lock(local_lock),.local_a_we(local_a_we),.local_a_addr(local_a_addr),
        .local_a_data(local_a_data),.local_a_strobe(local_a_strobe),.local_c_index(local_c_index),
        .local_c_data(local_c_data),.local_busy(local_busy),.local_done(local_done),
        .local_m(local_m),.local_n(local_n),.local_k(local_k));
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

    task automatic wait_done;
        reg [31:0] status;integer attempt;
        begin
            status=0;attempt=0;
            while(status!=2 && attempt<10000)begin
                read_word('h10,status,0);attempt=attempt+1;
                if(status&4)$fatal(1,"unexpected engine fault");
            end
            if(status!=2)$fatal(1,"completion timeout");
        end
    endtask
    integer fd,parsed,kind,which,lines,tries;
    integer replay_weights=0,replay_biases=0,golden_bytes=0,warm=0;
    reg [15:0] address;reg [31:0] expected,value;
    initial begin
        #100;@(negedge clk);resetn=1;
        target=1;read_word(0,value,0);if(value!='h4149544d)$fatal(1,"tensor ID");
        read_word(8,value,0);if(value!=63)$fatal(1,"tensor capabilities");
        read_word(4,value,0);if(value!=2)$fatal(1,"tensor ABI");
        read_word('h4c,value,0);if(value!=0)$fatal(1,"reset invalidates bias cache");
        write_word('h4c,'h12345678,15,0);write_word('hc,4,15,0);
        read_word('h4c,value,0);if(value!='h12345678)$fatal(1,"abort preserves bias cache");
        write_word('h2000,0,15,0);read_word('h4c,value,0);if(value!=0)$fatal(1,"bias write invalidates cache");
        read_word('h48,value,0);if(value!=8192)$fatal(1,"activation capacity");
        write_word('h4000,'hff00aaff,1,2);read_word('h4001,value,2);
        write_word('h14,6,15,2);write_word('h18,4097,15,2);write_word('h1c,'h20,15,2);
        write_word('h14,2,15,0);write_word('h18,1,15,0);write_word('hc,1,15,2);write_word('hc,2,15,0);
        // Signed-only pool windows exercise NHWC channel and row strides.
        write_word('h5000,'hfdfeff80,15,0);write_word('h5004,'hf9fafbfc,15,0);
        write_word('h30,4096,15,0);write_word('h34,0,15,0);write_word('h38,4,15,0);
        write_word('h40,2,15,0);write_word('h44,1,15,0);
        write_word('h14,3,15,0);write_word('h18,2,15,0);write_word('hc,1,15,0);wait_done;
        read_word('h4000,value,0);if(value[15:0]!='hfffe)$fatal(1,"negative NHWC pooling");
        write_word('h30,0,15,0);write_word('h14,4,15,0);write_word('hc,1,15,0);wait_done;
        read_word('h28,value,0);if(value!=1)$fatal(1,"signed local argmax");
        write_word('h4000,'h80808080,15,0);write_word('h18,4,15,0);write_word('hc,1,15,0);wait_done;
        read_word('h28,value,0);if(value!=0)$fatal(1,"argmax first tie");
        // Invalid gathered source must fault instead of wrapping within RAM.
        target=0;write_word('h14,1,15,0);write_word('h18,1,15,0);write_word('h1c,1,15,0);
        target=1;write_word('h1000,4095,15,0);write_word('h80,8191,15,0);
        write_word('h14,5,15,0);write_word('h18,1,15,0);write_word('hc,1,15,0);
        read_word('h10,value,0);if(value!=4)$fatal(1,"gather bounds");write_word('hc,4,15,0);
        // Both engines reject CPU mutation during local ownership. ABORT then
        // permits a new job to repopulate every required activation byte.
        write_word('h4000,'hff80aa00,15,0);write_word('h30,0,15,0);write_word('h34,0,15,0);
        write_word('h14,1,15,0);write_word('h18,4096,15,0);write_word('hc,1,15,0);
        write_word('h4000,0,15,2);read_word('h4000,value,2);
        target=0;write_word('h2000,0,15,2);write_word('hc,1,15,2);
        target=1;write_word('hc,4,15,0);read_word('h10,value,0);if(value!=0)$fatal(1,"abort");
        fd=$fopen("tensor-replay.txt","r");if(!fd)$fatal(1,"missing production replay");lines=0;
        while(!$feof(fd))begin
            parsed=$fscanf(fd,"%d %d %h %h\n",kind,which,address,expected);
            if(parsed==4)begin
                lines=lines+1;target=which;
                if(kind==0)begin
                    if(target==0 && address>='h4000)begin
                        if(warm)$fatal(1,"warm inference uploads weights");
                        replay_weights=replay_weights+1;
                    end
                    if(target==1 && address>='h2000 && address<'h2100)begin
                        if(warm)$fatal(1,"warm inference uploads biases");
                        replay_biases=replay_biases+1;
                    end
                    if(target==0 && address>='h1000 && address<'h2800)
                        $fatal(1,"CPU A/B upload in production replay");
                    write_word(address,expected,15,0);
                end
                else if(kind==2)begin
                    golden_bytes=golden_bytes+1;
                    read_word(address & 16'hfffc,value,0);
                    if(((value>>(address[1:0]*8))&255)!=expected)
                        $fatal(1,"golden activation line=%0d address=%h got=%h expected=%h",lines,address,value,expected);
                end else begin
                    if(target==0 && address=='h3c && expected!=0)warm=1;
                    read_word(address,value,0);tries=0;
                    if(address=='h10 && expected==2)begin
                        while(value!=2 && tries<100000)begin
                            if(value&4)$fatal(1,"engine fault line=%0d",lines);
                            read_word(address,value,0);tries=tries+1;
                        end
                    end
                    if(value!==expected)$fatal(1,"replay line=%0d target=%0d addr=%h got=%h expected=%h",lines,target,address,value,expected);
                end
            end
        end
        $fclose(fd);
        if(!warm || replay_weights!=11060 || replay_biases!=60 || golden_bytes!=12140)
            $fatal(1,"cold/warm replay coverage weights=%0d biases=%0d golden=%0d",replay_weights,replay_biases,golden_bytes);
        $display("AITM RTL PASS: cold/warm production replay, golden bytes, resident weights/biases, local gather/pool, bounds and abort (%0d records)",lines);
        $finish;
    end
    initial begin #100000000; $fatal(1,"integrated RTL timeout");end
endmodule
