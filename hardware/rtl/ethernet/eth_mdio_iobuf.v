// Module: Top-level MDIO bidirectional pin handling for the existing PHY management interface.
`timescale 1ns / 1ps

module eth_mdio_iobuf (
    input  wire mdio_o,
    input  wire mdio_t,
    output wire mdio_i,
    inout  wire mdio
);

    IOBUF mdio_buffer (
        .I  (mdio_o),
        .T  (mdio_t),
        .O  (mdio_i),
        .IO (mdio)
    );

endmodule
