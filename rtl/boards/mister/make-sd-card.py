# Derive sd_card.sv from the framework's sys/sd_card.sv:
#   python3 make-sd-card.py ../../build/mister/Template_MiSTer/sys/sd_card.sv sd_card.sv
import sys
src, dst = sys.argv[1], sys.argv[2]
s = open(src, newline='').read().replace('\r\n', '\n')


def rep(a, b):
    global s
    assert a in s, a[:60]
    s = s.replace(a, b, 1)


rep("""// http://elm-chan.org/docs/mmc/mmc_e.html
//
/////////////////////////////////////////////////////////////////////////
""", """// http://elm-chan.org/docs/mmc/mmc_e.html
//
/////////////////////////////////////////////////////////////////////////
//
// WikiReader copy of MiSTer's sys/sd_card.sv (Template_MiSTer d6324f23),
// renamed wikireader_sd_card, with these changes for the Linux SD host
// driver (linux/overlay/drivers/mmc/host/s1c33-sd.c), all following the
// SD specification:
//  - READ_OCR (CMD58) reports the 2.7-3.6 V window in OCR bits 23:15.
//    Linux's MMC core stops initializing a card whose OCR lacks a
//    voltage in the host's range ("no support for card's volts").
//  - Each data block (sectors, CSD and CID) is followed by its CRC16
//    instead of two 0xFF bytes. The Linux driver checks the CRC of every
//    block.
//  - CSD and CID go out from their most significant byte. The original
//    sends byte 0 of the 128-bit vector first, so Linux reads CSD
//    structure version 3 from the CRC7 byte.
//  - SEND_SCR (ACMD51) returns the SD configuration register: SD spec
//    2.00, 1- and 4-bit buses. Linux stops initializing the card when the
//    SCR read fails.
//  - SD_STATUS (ACMD13) returns its R2 response and a 64-byte status
//    block of zeros (no speed class, no allocation unit size), where the
//    original sends the token in place of R2's second byte.
//  - SWITCH_FUNC (CMD6) returns a 64-byte switch status with only the
//    default function in each group, so Linux keeps default speed.
//  - The CID holds a valid manufacturing date and the product name
//    WIKIR; the original vector reads as binary in the product name.
// The boot loader and Grifo (ChaN's mmc.c) work with either.
""")
rep("module sd_card #(parameter WIDE = 0, OCTAL=0)",
    "module wikireader_sd_card #(parameter WIDE = 0, OCTAL=0)")
import re
m = re.search(r"localparam RD_STATE_WAIT_M\s*= 5;", s)
assert m
s = s[:m.end()] + "\nlocalparam RD_STATE_SEND_CRC     = 6;" + s[m.end():]
rep("wire       last_bit = &bit_cnt || OCTAL;",
    """wire       last_bit = &bit_cnt || OCTAL;""")
rep("""	reg [31:0] arg;
""", """	reg [31:0] arg;
	reg [15:0] crc;
	reg        crc_byte;
""")
rep("""				RD_STATE_SEND_TOKEN: begin
					miso <= DATA_TOKEN[~bit_cnt -:SZ];
""", """				RD_STATE_SEND_TOKEN: begin
					miso <= DATA_TOKEN[~bit_cnt -:SZ];
					crc <= 0;
""")
rep("""				RD_STATE_SEND_DATA: begin

					miso <= (cmd == 9) ? CSD[{buffer_ptr[3:0],~bit_cnt} -:SZ] : (cmd == 10) ? CID[{buffer_ptr[3:0],~bit_cnt} -:SZ] : buffer_dout[~bit_cnt -:SZ];

					if(last_bit) begin

						// sent 512 sector data bytes?
						if(cmd == 17 && &buffer_ptr) read_state <= RD_STATE_IDLE;
						else if(cmd == 18 && &buffer_ptr) begin
							read_state <= RD_STATE_WAIT_M;
							wait_m_cnt <= 0;
						end

						// sent 16 cid/csd data bytes?
						else if((cmd == 9 || cmd == 10) && &buffer_ptr[3:0]) read_state <= RD_STATE_IDLE;

						// not done yet -> trigger read of next data byte
						else buffer_ptr <= buffer_ptr + 1'd1;
					end
				end
""", """				RD_STATE_SEND_DATA: begin

					// CSD and CID go out from their most significant byte
					data_bit = (cmd == 9) ? CSD[{~buffer_ptr[3:0],~bit_cnt}] : (cmd == 10) ? CID[{~buffer_ptr[3:0],~bit_cnt}] : buffer_dout[~bit_cnt];
					miso <= data_bit;
					// CRC16-CCITT (x^16 + x^12 + x^5 + 1) of the bits sent
					crc <= {crc[14:0], 1'b0} ^ ((crc[15] ^ data_bit) ? 16'h1021 : 16'h0000);

					if(last_bit) begin
						// sent 512 sector data bytes or 16 cid/csd data bytes?
						if(((cmd == 17 || cmd == 18) && &buffer_ptr) || ((cmd == 9 || cmd == 10) && &buffer_ptr[3:0])) begin
							read_state <= RD_STATE_SEND_CRC;
							crc_byte <= 0;
						end

						// not done yet -> trigger read of next data byte
						else buffer_ptr <= buffer_ptr + 1'd1;
					end
				end

				// send the block's CRC16, most significant bit first
				RD_STATE_SEND_CRC: begin
					miso <= crc[15];
					crc <= {crc[14:0], 1'b0};
					if(last_bit) begin
						crc_byte <= 1;
						if(crc_byte) begin
							if(cmd == 18) begin
								read_state <= RD_STATE_WAIT_M;
								wait_m_cnt <= 0;
							end
							else read_state <= RD_STATE_IDLE;
						end
					end
				end
""")
rep("""	reg  [2:0] read_state;
""", """	reg        data_bit;
	reg  [2:0] read_state;
""")
rep("						58: reply <= { 8'h00, 1'b1, csd_sdhc, 30'd0 }; // bit 30 = 1 -> high capacity card",
    "						58: reply <= { 8'h00, 1'b1, csd_sdhc, 6'd0, 9'h1ff, 15'd0 }; // bit 30 = 1 -> high capacity card, bits 23:15 = 2.7-3.6 V")
rep("""module wikireader_sd_card #(parameter WIDE = 0, OCTAL=0)""",
    """module wikireader_sd_card #(parameter WIDE = 0, OCTAL=0) // OCTAL=1 is not supported""")
rep("""wire [127:0] CID =""", """// SD configuration register: SD_SPEC 2 (2.00), SD_BUS_WIDTHS 1 and 4 bits.
wire  [63:0] SCR = 64'h0205_0000_0000_0000;
wire [127:0] CID =""")
rep("""					if(byte_cnt == NCR && last_bit) read_state <= (cmd == 9 || cmd == 10) ? RD_STATE_SEND_TOKEN : RD_STATE_WAIT_IO;""",
    """					if(byte_cnt == NCR && last_bit) read_state <= (cmd == 9 || cmd == 10 || cmd == 51) ? RD_STATE_SEND_TOKEN : RD_STATE_WAIT_IO;""")
rep("""					data_bit = (cmd == 9) ? CSD[{~buffer_ptr[3:0],~bit_cnt}] : (cmd == 10) ? CID[{~buffer_ptr[3:0],~bit_cnt}] : buffer_dout[~bit_cnt];""",
    """					data_bit = (cmd == 9) ? CSD[{~buffer_ptr[3:0],~bit_cnt}] : (cmd == 10) ? CID[{~buffer_ptr[3:0],~bit_cnt}] :
					           (cmd == 51) ? SCR[{~buffer_ptr[2:0],~bit_cnt}] : buffer_dout[~bit_cnt];""")
rep("""						if(((cmd == 17 || cmd == 18) && &buffer_ptr) || ((cmd == 9 || cmd == 10) && &buffer_ptr[3:0])) begin""",
    """						if(((cmd == 17 || cmd == 18) && &buffer_ptr) || ((cmd == 9 || cmd == 10) && &buffer_ptr[3:0]) ||
						   (cmd == 51 && &buffer_ptr[2:0])) begin""")
rep("""						// ACMD41: APP_SEND_OP_COND""", """						// ACMD51: SEND_SCR
						51: if(cmd55) begin
								reply[39:32] <= 0;
								read_state <= RD_STATE_START;
							end

						// ACMD41: APP_SEND_OP_COND""")
rep("""					if(byte_cnt == NCR && last_bit) read_state <= (cmd == 9 || cmd == 10 || cmd == 51) ? RD_STATE_SEND_TOKEN : RD_STATE_WAIT_IO;""",
    """					// ACMD13's R2 response is a byte longer than R1
					if(byte_cnt == (cmd == 13 ? NCR + 1 : NCR) && last_bit) read_state <= (cmd == 9 || cmd == 10 || cmd == 51 || cmd == 13) ? RD_STATE_SEND_TOKEN : RD_STATE_WAIT_IO;""")
rep("""					           (cmd == 51) ? SCR[{~buffer_ptr[2:0],~bit_cnt}] : buffer_dout[~bit_cnt];""",
    """					           (cmd == 51) ? SCR[{~buffer_ptr[2:0],~bit_cnt}] : (cmd == 13) ? 1'b0 : buffer_dout[~bit_cnt];""")
rep("""						   (cmd == 51 && &buffer_ptr[2:0])) begin""",
    """						   (cmd == 51 && &buffer_ptr[2:0]) || (cmd == 13 && &buffer_ptr[5:0])) begin""")
rep("""						13: reply[39:24] <= 16'h0000;""",
    """						13: begin
								reply[39:24] <= 16'h0000;
								// ACMD13: SD_STATUS, a 64-byte block after R2
								if(cmd55) read_state <= RD_STATE_START;
							end""")
import re as _re
m = _re.search(r"wire \[127:0\] CID = [^;]*;", s)
assert m
s = s[:m.start()] + """// MID 0, OID "WR", PNM "WIKIR", PRV 1.0, PSN 1, MDT 2026-12, CRC7 unused.
wire [127:0] CID = {8'h00, "WR", "WIKIR", 8'h10, 32'h0000_0001, 4'h0, 8'd26, 4'd12, 7'h00, 1'b1};
// SWITCH_FUNC status: 100 mA, only function 0 in groups 6 to 1, function 0
// selected in each, data structure version 0.
wire [511:0] SWITCH_STATUS = {16'd100, {6{16'h0001}}, 24'h000000, 8'h00, 368'd0};""" + s[m.end():]
rep("""(cmd == 9 || cmd == 10 || cmd == 51 || cmd == 13) ? RD_STATE_SEND_TOKEN""",
    """(cmd == 9 || cmd == 10 || cmd == 51 || cmd == 13 || cmd == 6) ? RD_STATE_SEND_TOKEN""")
rep("""(cmd == 13) ? 1'b0 : buffer_dout[~bit_cnt];""",
    """(cmd == 13) ? 1'b0 :
					           (cmd == 6) ? SWITCH_STATUS[{~buffer_ptr[5:0],~bit_cnt}] : buffer_dout[~bit_cnt];""")
rep("""(cmd == 13 && &buffer_ptr[5:0])) begin""",
    """((cmd == 13 || cmd == 6) && &buffer_ptr[5:0])) begin""")
rep("""						// ACMD51: SEND_SCR""", """						// CMD6: SWITCH_FUNC, a 64-byte status block
						 6: if(!cmd55) begin
								reply[39:32] <= 0;
								read_state <= RD_STATE_START;
							end

						// ACMD51: SEND_SCR""")
# The original uses these names before their declarations, which IEEE 1800
# disallows and Verilator 5.055 rejects. Port widths come from the parameters,
# and the signals move ahead of the RAM.
for name, width in (("AW", "WIDE ? 7 : 8"), ("DW", "WIDE ? 15 : 7"), ("SW", "OCTAL ? 7 : 0")):
    head, ports, body = s.partition("\n);\n")
    assert f"[{name}:0]" in head
    s = head.replace(f"[{name}:0]", f"[({width}):0]") + ports + body
signals = """reg  [8:0] buffer_ptr;
reg  [7:0] buffer_din;
wire [7:0] buffer_dout;
reg        buffer_wr;

reg  [1:0] sd_buf, spi_buf;

"""
rep(signals, "")
rep("altsyncram sdbuf\n", signals + "altsyncram sdbuf\n")
open(dst, 'w').write(s)
