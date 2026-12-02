// Module: Forward the PHY reference clock using the preserved FPGA output-clock primitive.
`timescale 1ns / 1ps

module eth_refclk_out (
    input  wire clk_50m,
    output wire eth_refclk
);

    ODDR #(
        .DDR_CLK_EDGE("SAME_EDGE"),
        .INIT(1'b0),
        .SRTYPE("SYNC")
    ) oddr_inst (
        .Q (eth_refclk),
        .C (clk_50m),
        .CE(1'b1),
        .D1(1'b1),
        .D2(1'b0),
        .R (1'b0),
        .S (1'b0)
    );

endmodule
