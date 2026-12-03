// Purpose: Deterministic AXI/GEMM RTL checks: signed arithmetic, tails, byte strobes, split channels, stalls and cancellation.
`timescale 1ns/1ps
module tb_ai_tile;
    reg clk=0; always #5 clk=~clk;
    reg resetn=0;
    reg [15:0] awaddr=0, araddr=0;
    reg awvalid=0,wvalid=0,bready=0,arvalid=0,rready=0;
    reg [31:0] wdata=0; reg [3:0] wstrb=15;
    wire awready,wready,bvalid,arready,rvalid;
    wire [1:0] bresp,rresp; wire [31:0] rdata;
    ai_tile_axi dut(.local_lock(1'b0),.local_a_we(1'b0),.local_a_addr(11'd0),.local_a_data(32'd0),.local_a_strobe(4'd0),.local_c_index(6'd0),.clk(clk),.resetn(resetn),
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
    function automatic integer a(input integer r,input integer k,input integer seed);
        a=((r*31+k*17+seed*7)%256)-128;
    endfunction
    function automatic integer b(input integer c,input integer k,input integer seed);
        b=((c*29+k*11+seed*13)%256)-128;
    endfunction
    task automatic matrix(input integer m,input integer n,input integer k,input integer seed,input integer resident);
        reg[31:0] packed_word,status,value;
        integer r,c,p,j,expected,tries,av,bv,model_start;
        begin
            model_start=resident==2 ? 49152-n*((k+3)/4)*4 : 0;
            for(r=0;r<m;r=r+1) for(p=0;p<k;p=p+4) begin
                packed_word=0;for(j=0;j<4 && p+j<k;j=j+1) packed_word=packed_word|((a(r,p+j,seed)&255)<<(j*8));
                write_word(16'h1000+r*256+p,packed_word,15,0);
            end
            for(c=0;c<n;c=c+1) for(p=0;p<k;p=p+4) begin
                packed_word=0;for(j=0;j<4 && p+j<k;j=j+1) packed_word=packed_word|((b(c,p+j,seed)&255)<<(j*8));
                if(resident)write_word(16'h4000+model_start+c*((k+3)/4)*4+p,packed_word,15,0);
                else write_word(16'h2000+c*256+p,packed_word,15,0);
            end
            write_word('h14,m,15,0);write_word('h18,n,15,0);write_word('h1c,k,15,0);
            if(resident)begin
                write_word('h3c,'h12345678,15,0);write_word('h38,model_start,15,0);write_word('hc,8,15,0);
                if(k==256)begin
                    write_word('h4000,0,15,2);write_word('h3c,0,15,2);write_word('h2000,0,15,2);
                end
                tries=0;status=0;
                while(status!=2 && tries<1000)begin read_word('h10,status,0);tries=tries+1;end
                if(status!=2)$fatal(1,"resident B loader timeout");
                read_word('h20,value,0);if(value!=2*n*((k+3)/4))$fatal(1,"B loader cycles");
                read_word('h3c,value,0);if(value!='h12345678)$fatal(1,"B loader corrupted tag");
            end
            write_word('hc,1,15,0);
            if(k==256) begin
                write_word('h1000,'hdeadbeef,15,2); // busy write must be rejected
                read_word('h3000,value,2);
            end
            tries=0;status=0;
            while((status&2)==0 && tries<100) begin read_word('h10,status,0);tries=tries+1;end
            if(tries==100 || (status&5)!=0) $fatal(1,"completion/status failure %h",status);
            read_word('h20,value,0);if(value!=k+1) $fatal(1,"cycle counter");
            for(r=0;r<8;r=r+1) for(c=0;c<8;c=c+1) begin
                expected=0;
                if(r<m && c<n) for(p=0;p<k;p=p+1) begin
                    av=a(r,p,seed);bv=b(c,p,seed);expected=expected+av*bv;
                end
                read_word('h3000+(r*8+c)*4,value,0);
                if($signed(value)!==expected) $fatal(1,"MAC mismatch M=%0d N=%0d K=%0d r=%0d c=%0d got=%0d expected=%0d",m,n,k,r,c,$signed(value),expected);
            end
        end
    endtask
    reg [31:0] v;
    initial begin
        #100;@(negedge clk);resetn=1;
        read_word(0,v,0);if(v!='h41493634) $fatal;
        read_word(4,v,0);if(v!=2)$fatal;
        read_word(8,v,0);if(v!=7)$fatal;
        read_word('h40,v,0);if(v!=49152)$fatal;
        read_word('h3c,v,0);if(v!=0)$fatal;
        read_word('h28,v,0);if(v!=64) $fatal;
        write_word('hc,1,15,2);read_word('h10,v,0);if(v!=4) $fatal;
        write_word('hc,2,15,0);
        write_word('h14,9,15,2);write_word('h14,1,1,2);read_word('hffff,v,2);
        matrix(8,8,256,1,1); matrix(6,3,25,2,1); matrix(1,2,84,3,0);
        matrix(8,8,150,4,2);matrix(2,7,1,5,2);matrix(1,1,120,6,0);
        // Incomplete model writes cannot leave a valid cache identity. Bounds
        // reject a load crossing the end of model RAM instead of wrapping.
        write_word('h4000,0,1,2);write_word('h4001,0,15,2);
        write_word('h38,2,15,2);write_word('h38,49152,15,2);
        write_word('h38,49148,15,0);write_word('h18,8,15,0);write_word('h1c,256,15,0);
        write_word('hc,8,15,2);write_word('hc,2,15,0);
        write_word('h4000,0,15,0);read_word('h3c,v,0);if(v!=0)$fatal(1,"model write invalidation");
        write_word('h38,0,15,0);write_word('hc,8,15,2);write_word('hc,2,15,0);
        write_word('h3c,'h12345678,15,0);write_word('hc,8,15,0);write_word('hc,4,15,0);
        read_word('h10,v,0);if(v!=0)$fatal(1,"B loader abort");
        read_word('h3c,v,0);if(v!='h12345678)$fatal(1,"abort must retain model");
        // Byte strobes, negative bytes, and a restart after abort.
        write_word('h1000,'hffffffff,15,0);write_word('h1000,'h11223344,5,0);
        write_word('h2000,'h01010101,15,0);
        write_word('h14,1,15,0);write_word('h18,1,15,0);write_word('h1c,4,15,0);write_word('hc,1,15,0);
        read_word('h10,v,0);read_word('h3000,v,0);if($signed(v)!=100) $fatal(1,"byte strobe mismatch");
        write_word('h1c,256,15,0);write_word('hc,1,15,0);write_word('hc,4,15,0);
        read_word('h10,v,0);if(v!=0) $fatal(1,"abort did not quiesce");
        matrix(1,1,25,7,1);
        @(negedge clk);resetn=0;repeat(3)@(negedge clk);resetn=1;
        read_word('h3c,v,0);if(v!=0)$fatal(1,"hardware reset invalidates model");
        $display("AI64 RTL PASS: signed MACs, resident B loads, bounds, cache tags, tails, AXI and abort/reset");
        $finish;
    end
    initial begin #20000000;$fatal(1,"test timeout");end
endmodule
