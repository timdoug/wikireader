// The core's PLL: 50 MHz in, the 60 MHz CPU clock on outclk_0 and the same
// frequency at the SDRAM clock phase on outclk_1 (WikiReader.sdc has the
// timing behind that phase).
`timescale 1 ps / 1 ps
module pll (
	input  wire refclk,
	input  wire rst,
	output wire outclk_0,
	output wire outclk_1,
	output wire locked
);
	pll_0002 pll_inst (
		.refclk(refclk),
		.rst(rst),
		.outclk_0(outclk_0),
		.outclk_1(outclk_1),
		.locked(locked)
	);
endmodule
