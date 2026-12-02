// Module: Expose DDR readiness and a millisecond counter to MicroBlaze through the boot GPIO interface.
`timescale 1ns/1ps
// The MIG flag is in ui_clk. Only the registered, synchronized level enters AXI.
module boot_status (
    input wire clk,
    input wire resetn,
    input wire mig_ready,
    output wire ready,
    output reg [31:0] milliseconds
);
    xpm_cdc_single #(.DEST_SYNC_FF(3), .SRC_INPUT_REG(0)) ready_cdc (
        .src_clk(1'b0), .src_in(mig_ready), .dest_clk(clk), .dest_out(ready)
    );
    reg [16:0] divider;
    always @(posedge clk) begin
        if (!resetn) begin
            divider <= 0;
            milliseconds <= 0;
        end else if (divider == 17'd99999) begin
            divider <= 0;
            milliseconds <= milliseconds + 1'b1;
        end else begin
            divider <= divider + 1'b1;
        end
    end
endmodule
