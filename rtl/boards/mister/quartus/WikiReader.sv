//============================================================================
//
//  WikiReader for MiSTer: the S1C33E07 WikiReader fabric (rtl/) behind the
//  MiSTer framework. The CPU runs at 60 MHz, main memory is the SDRAM
//  module, the SD card is the image mounted in the OSD, and the boot flash
//  image is built in.
//
//  This program is free software; you can redistribute it and/or modify it
//  under the terms of the GNU General Public License as published by the Free
//  Software Foundation; either version 2 of the License, or (at your option)
//  any later version.
//
//============================================================================

module emu
(
	`include "sys/emu_ports.vh"
);

assign ADC_BUS  = 'Z;
assign USER_OUT = '1;
assign {UART_RTS, UART_DTR} = 0;
assign {SD_SCK, SD_MOSI, SD_CS} = 'Z;
assign {DDRAM_CLK, DDRAM_BURSTCNT, DDRAM_ADDR, DDRAM_DIN, DDRAM_BE, DDRAM_RD, DDRAM_WE} = '0;

assign VGA_SL = 0;
assign VGA_F1 = 0;
assign VGA_SCALER  = 0;
assign VGA_DISABLE = 0;
assign HDMI_FREEZE = 0;
assign HDMI_BLACKOUT = 0;
assign HDMI_BOB_DEINT = 0;

assign AUDIO_S = 0;
assign AUDIO_L = 0;
assign AUDIO_R = 0;
assign AUDIO_MIX = 0;

assign LED_POWER = 0;
assign BUTTONS = 0;

//////////////////////////////////////////////////////////////////

// The guest image is 240x208 square dots.
wire [1:0] ar = status[122:121];
assign VIDEO_ARX = (!ar) ? 12'd15 : (ar - 1'd1);
assign VIDEO_ARY = (!ar) ? 12'd13 : 12'd0;

`include "build_id.v"
localparam CONF_STR = {
	"WikiReader;;",
	"-;",
	"S0,IMGVHDBIN,Mount SD card;",
	"-;",
	"O[122:121],Aspect ratio,Original,Full Screen,[ARC1],[ARC2];",
	"O[1],Colours,Black on white,White on black;",
	"-;",
	"T[0],Reset;",
	"R[0],Reset and close OSD;",
	"J1,Touch,Search,History,Random;",
	"jn,A,B,X,Y;",
	"V,v",`BUILD_DATE
};

wire  [1:0] buttons;
wire [127:0] status;
wire  [10:0] ps2_key;
wire  [24:0] ps2_mouse;
wire  [31:0] joystick_0;

wire        img_mounted;
wire        img_readonly;
wire [63:0] img_size;
wire [31:0] sd_lba;
wire        sd_rd, sd_wr, sd_ack;
wire  [8:0] sd_buff_addr;
wire  [7:0] sd_buff_dout, sd_buff_din;
wire        sd_buff_wr;

hps_io #(.CONF_STR(CONF_STR), .VDNUM(1), .BLKSZ(2)) hps_io
(
	.clk_sys(clk_sys),
	.HPS_BUS(HPS_BUS),
	.EXT_BUS(),
	.gamma_bus(),

	.buttons(buttons),
	.status(status),
	.status_menumask(16'd0),

	.ps2_key(ps2_key),
	.ps2_mouse(ps2_mouse),
	.joystick_0(joystick_0),

	.img_mounted(img_mounted),
	.img_readonly(img_readonly),
	.img_size(img_size),
	.sd_lba('{sd_lba}),
	.sd_blk_cnt('{6'd0}),
	.sd_rd(sd_rd),
	.sd_wr(sd_wr),
	.sd_ack(sd_ack),
	.sd_buff_addr(sd_buff_addr),
	.sd_buff_dout(sd_buff_dout),
	.sd_buff_din('{sd_buff_din}),
	.sd_buff_wr(sd_buff_wr)
);

///////////////////////   CLOCKS   ///////////////////////////////

// clk_sys is the CPU clock. clk_sdram, the same frequency at a fixed
// phase, goes to the SDRAM clock pin (see WikiReader.sdc).
wire clk_sys, clk_sdram, locked;
pll pll
(
	.refclk(CLK_50M),
	.rst(0),
	.outclk_0(clk_sys),
	.outclk_1(clk_sdram),
	.locked(locked)
);

altddio_out
#(
	.extend_oe_disable("OFF"),
	.intended_device_family("Cyclone V"),
	.invert_output("OFF"),
	.lpm_hint("UNUSED"),
	.lpm_type("altddio_out"),
	.oe_reg("UNREGISTERED"),
	.power_up_high("OFF"),
	.width(1)
)
sdramclk_ddr
(
	.datain_h(1'b1),
	.datain_l(1'b0),
	.outclock(clk_sdram),
	.dataout(SDRAM_CLK),
	.aclr(1'b0),
	.aset(1'b0),
	.oe(1'b1),
	.outclocken(1'b1),
	.sclr(1'b0),
	.sset(1'b0)
);

// The WikiReader is held in reset until an image is mounted, and mounting
// another image restarts it: a card swap with the power off.
reg mounted = 0;
reg [3:0] mount_reset = 0;
always @(posedge clk_sys) begin
	if (img_mounted) begin
		mounted <= img_size != 0;
		mount_reset <= 4'hf;
	end else if (mount_reset != 0) begin
		mount_reset <= mount_reset - 1'd1;
	end
end

wire reset_n = locked && mounted && mount_reset == 0 && !(RESET | status[0] | buttons[1]);

///////////////////////   SYSTEM   ///////////////////////////////

wire        ce_pix, hsync, vsync, hblank, vblank;
wire  [7:0] video_r, video_g, video_b;
wire        sd_dq_oe;
wire [15:0] sd_dq_out;
wire  [1:0] sd_dqm;
wire  [1:0] led_n;

mister_system #(.CLOCK_HZ(60000000)) system
(
	.clk(clk_sys),
	.reset_n(reset_n),

	.ps2_key(ps2_key),
	.ps2_mouse(ps2_mouse),
	.joystick(joystick_0),

	.uart_rx(UART_RXD),
	.uart_tx(UART_TXD),

	.img_mounted(img_mounted),
	.img_size(img_size),
	.sd_lba(sd_lba),
	.sd_rd(sd_rd),
	.sd_wr(sd_wr),
	.sd_ack(sd_ack),
	.sd_buff_addr(sd_buff_addr),
	.sd_buff_dout(sd_buff_dout),
	.sd_buff_din(sd_buff_din),
	.sd_buff_wr(sd_buff_wr),

	.ce_pix(ce_pix),
	.hsync(hsync),
	.vsync(vsync),
	.hblank(hblank),
	.vblank(vblank),
	.video_r(video_r),
	.video_g(video_g),
	.video_b(video_b),

	.sd_cke(SDRAM_CKE),
	.sd_cs_n_ram(SDRAM_nCS),
	.sd_ras_n(SDRAM_nRAS),
	.sd_cas_n(SDRAM_nCAS),
	.sd_we_n(SDRAM_nWE),
	.sd_ba(SDRAM_BA),
	.sd_a(SDRAM_A),
	.sd_dqm(sd_dqm),
	.sd_dq_out(sd_dq_out),
	.sd_dq_oe(sd_dq_oe),
	.sd_dq_in(SDRAM_DQ),

	.led_n(led_n),
	.retire_valid(),
	.retire_pc()
);

assign SDRAM_DQ = sd_dq_oe ? sd_dq_out : 16'hZZZZ;
assign {SDRAM_DQMH, SDRAM_DQML} = sd_dqm;

assign CLK_VIDEO = clk_sys;
assign CE_PIXEL = ce_pix;

assign VGA_DE = ~(hblank | vblank);
assign VGA_HS = hsync;
assign VGA_VS = vsync;
wire invert = status[1] && VGA_DE;
assign VGA_R  = invert ? ~video_r : video_r;
assign VGA_G  = invert ? ~video_g : video_g;
assign VGA_B  = invert ? ~video_b : video_b;

// The user LED is lit while the CPU runs (off in the guest's HALT and
// SLP), the disk LED during an SD transfer.
assign LED_USER = led_n[0];
assign LED_DISK = {1'b0, sd_ack};

endmodule
