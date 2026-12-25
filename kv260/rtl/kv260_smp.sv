// Private, physically tagged L1s for the KV260 C33 cluster. There is
// exactly one ordering point for misses and writes (including ARM DMA).
// Writes go through to L2 and update every resident copy. The second
// tag port looks up the broadcast line while the shared port prepares
// its byte lanes. A colliding read is retried, independent of the
// device's block RAM read-during-write mode.
module kv260_smp_cache #(
    parameter integer B = 10
) (
    input wire         clk,
    input wire [27:0]  lookup,
    output wire        hit,
    output reg         collision,
    output reg [127:0] data,
    input wire         fill,
    input wire [27:0]  fill_line,
    input wire [127:0] fill_data,
    input wire         check,
    input wire [27:0]  check_line,
    input wire [15:0]  lanes,
    input wire [127:0] update_data
);
    localparam integer TAG = 28-B;
    (* ram_style = "block" *) reg [TAG:0] tags [0:(1<<B)-1];
    (* ram_style = "block" *) reg [127:0] lines [0:(1<<B)-1];
    initial
        for (integer j = 0; j < (1<<B); j = j+1)
            tags[j] = 0;

    reg [TAG:0] tag_q, check_q;
    reg [TAG-1:0] wanted;
    reg [27:0] store_line;
    reg store = 0;
    wire update = store && check_q == {1'b1, store_line[27:B]};
    wire [B-1:0] index = fill ? fill_line[B-1:0] : store_line[B-1:0];
    wire [B-1:0] tag_index = fill ? fill_line[B-1:0] : check_line[B-1:0];
    wire [127:0] write_data = fill ? fill_data : update_data;
    assign hit = tag_q == {1'b1, wanted} && !collision;

    always @(posedge clk) begin
        wanted <= lookup[27:B];
        tag_q <= tags[lookup[B-1:0]];
        data <= lines[lookup[B-1:0]];
        collision <= (fill || update) && index == lookup[B-1:0];
        store <= check;
        store_line <= check_line;
        if (fill)
            tags[tag_index] <= {1'b1, fill_line[27:B]};
        else if (check)
            check_q <= tags[tag_index];
        for (integer b = 0; b < 16; b = b+1)
            if (fill || (update && lanes[b]))
                lines[index][8*b+:8] <= write_data[8*b+:8];
    end
`ifdef VERILATOR
    always @(posedge clk)
        if (fill && (store || check))
            $fatal(1, "L1 fill overlapped a broadcast");
`endif
endmodule

// Word registers at physical 0x00c00100. CPU0 keeps the ordinary ITC
// and timer. Every CPU also has a software interrupt and a one-shot
// microsecond timer. Software acknowledges each source explicitly.
module kv260_smp_control #(
    parameter integer N = 2,
    parameter integer CLOCK_HZ = 125000000
) (
    input wire clk, reset,
    input wire write,
    input wire [7:0] addr,
    input wire [31:0] wdata,
    output reg [31:0] rdata,
    output wire [N-1:0] enabled, ipi,
    output reg [N-1:0] timer
);
    localparam integer DIV = CLOCK_HZ / 1000000;
    reg [$clog2(DIV)-1:0] divider;
    wire tick = divider == $clog2(DIV)'(DIV-1);
    always @(posedge clk)
        divider <= reset || tick ? 0 : divider + 1'b1;

    reg [31:0] entry [0:N-1], pending [0:N-1], count [0:N-1];
    for (genvar cpu = 0; cpu < N; cpu = cpu+1) begin : local_irq
        wire sel = write && addr[3:2] == cpu;
        assign ipi[cpu] = |pending[cpu];
        assign enabled[cpu] = cpu == 0 || |entry[cpu];
        always @(posedge clk) begin
            if (reset) begin
                entry[cpu] <= 0;
                pending[cpu] <= 0;
                count[cpu] <= 0;
                timer[cpu] <= 0;
            end else begin
                if (sel && addr[7:4] == 1)
                    entry[cpu] <= wdata;
                if (sel && addr[7:4] == 2)
                    pending[cpu] <= pending[cpu] | wdata;
                if (sel && addr[7:4] == 3)
                    pending[cpu] <= pending[cpu] & ~wdata;
                if (sel && addr[7:4] == 4) begin
                    count[cpu] <= wdata;
                    timer[cpu] <= 0;
                end else if (tick && |count[cpu]) begin
                    count[cpu] <= count[cpu] - 1'b1;
                    timer[cpu] <= count[cpu] == 1;
                end
            end
        end
    end
    always @* begin
        rdata = addr == 0 ? 32'h534d5000 | N : 0;
        for (integer i = 0; i < N; i = i+1)
            if (addr[3:2] == 2'(i))
                case (addr[7:4])
                    1: rdata = entry[i];
                    2: rdata = pending[i];
                    4: rdata = count[i];
                    default: ;
                endcase
    end
endmodule

// A load hit returns locally in one clock, even on a cycle with N
// simultaneous loads and N instruction fetches. Instruction misses fill
// in the background (fetch retries). A data miss remains outstanding
// until its reply. A store must acquire the shared port *before* issue,
// so a blocked SC is still subject to reservation loss.
module kv260_smp #(
    parameter integer N = 2,
    parameter integer IB = 11,
    parameter integer DB = 10
) (
    input wire clk, reset,
    input wire [N-1:0] enabled,
    input wire [N-1:0] ci_req, ci_ext,
    input wire [N-1:0][31:0] ci_addr,
    output wire [N-1:0] ci_ready,
    output wire [N-1:0][15:0] ci_data, ci_upper,
    input wire [N-1:0] cd_req, cd_ext, cd_write, cd_copy, store_hint,
    input wire [N-1:0][31:0] cd_addr, cd_wdata,
    input wire [N-1:0][1:0] cd_size,
    output wire [N-1:0] cd_busy, cd_ready,
    output wire [N-1:0][31:0] cd_data,

    output wire i_req,
    output wire [31:0] i_addr,
    input wire i_ready,
    input wire [15:0] i_data, i_upper,
    output wire d_req, d_write, d_copy,
    output wire [N-1:0] source,
    output wire [31:0] d_addr, d_wdata,
    output wire [1:0] d_size,
    output wire [127:0] copy_data,
    input wire d_busy, d_store_busy, d_ready,
    input wire [31:0] d_data,
    input wire [127:0] result,

    input wire check,
    input wire [27:0] check_line,
    input wire [15:0] lanes,
    input wire [127:0] update_data
);
    localparam integer C = $clog2(N);
    function automatic [63:0] pack565(input [127:0] pixels);
        for (integer k = 0; k < 4; k = k+1)
            pack565[16*k +: 16] = {pixels[32*k+19 +: 5], pixels[32*k+10 +: 6], pixels[32*k+3 +: 5]};
    endfunction
    // Only the ROM and on-chip RAM need this port. Give each CPU two
    // adjacent slots because a dropped fetch retries every other cycle.
    // Keep physical address decoding out of the BRAM address selector.
    reg [C:0] phase;
    reg [C-1:0] local_q;
    wire [C-1:0] local_sel = phase[C:1];
    // The local RAM reads every cycle. Qualify the reply with lookup_i
    // below, keeping the physical address comparison out of i_req too.
    assign i_req = ci_req[local_sel] && enabled[local_sel];
    assign i_addr = ci_addr[local_sel];
    always @(posedge clk) begin
        phase <= reset || !(|enabled[N-1:1]) ? 0 : phase + 1'b1;
        local_q <= local_sel;
    end

    reg [N-1:0] imiss, load, external;
    reg [N-1:0][31:0] miss_addr, load_addr;
    reg [N-1:0][1:0] load_size;
    reg [N-1:0][127:0] saved;
    wire [N-1:0] data_miss, route_load;
    wire [2*N-1:0] want;

    // Round robin over one data and one fetch slot per CPU. Register
    // the grant so the arbiter isn't on the store backpressure path.
    reg active, writing;
    reg [C:0] sel, next, owner;
    wire [C-1:0] cpu = sel[C:1];
    wire fetch = sel[0];
    // The port can take the next request on a store acknowledgement.
    // Keep the previous owner for the reply. A read fill still needs
    // the second L1 tag port and excludes a new store on that clock.
    wire filling = active && !writing;
    always @* begin
        next = sel;
        for (integer k = 2*N; k > 0; k = k-1)
            if (want[sel + (C+1)'(k)])
                next = sel + (C+1)'(k);
    end
    assign d_write = !fetch && !route_load[cpu] && cd_write[cpu];
    assign d_req = !filling && !reset && enabled[cpu] &&
                   (fetch ? imiss[cpu] : route_load[cpu] ? data_miss[cpu] :
                    cd_req[cpu] && cd_write[cpu] && !data_miss[cpu]);
    assign d_addr = fetch ? miss_addr[cpu] : route_load[cpu] ? load_addr[cpu] : cd_addr[cpu];
    assign d_size = fetch ? 2'd2 : route_load[cpu] ? load_size[cpu] : cd_size[cpu];
    assign d_wdata = cd_wdata[cpu];
    assign d_copy = cd_copy[cpu];
    // The byte lanes consume the payload one cycle after acceptance.
    // By then even a source captured on the store edge is available.
    assign copy_data = saved[owner[C:1]];

    always @(posedge clk) begin
        if (reset) begin
            sel <= 0;
            active <= 0;
        end else if (d_req && !d_busy) begin
            active <= 1;
            writing <= d_write;
            owner <= sel;
            if (d_write)
                sel <= next;
        end else if (!active || d_ready) begin
            active <= 0;
            sel <= next;
        end
    end

    for (genvar p = 0; p < N; p = p+1) begin : ports
        wire selected = cpu == p;
        assign source[p] = selected && !fetch;
        wire replying = active && owner[C:1] == p;
        wire reply = replying && d_ready;
        wire i_fill = reply && owner[0];
        wire d_fill = reply && !owner[0] && !writing && external[p];
        wire i_hit, i_collision, d_hit;
        wire [127:0] i_line, d_line;
        kv260_smp_cache #(.B(IB)) icache (
            .clk(clk), .lookup(ci_addr[p][31:4]), .hit(i_hit), .collision(i_collision), .data(i_line),
            .fill(i_fill), .fill_line(miss_addr[p][31:4]), .fill_data(result),
            .check(check), .check_line(check_line), .lanes(lanes), .update_data(update_data)
        );
        kv260_smp_cache #(.B(DB)) dcache (
            .clk(clk), .lookup(cd_addr[p][31:4]), .hit(d_hit), .collision(), .data(d_line),
            .fill(d_fill), .fill_line(load_addr[p][31:4]), .fill_data(result),
            .check(check), .check_line(check_line), .lanes(lanes), .update_data(update_data)
        );

        reg lookup_i;
        reg [31:0] pc;
        wire [31:0] word = i_line[32*pc[3:2]+:32];
        assign ci_ready[p] = lookup_i ? i_hit : i_ready && local_q == p;
        assign ci_data[p] = lookup_i ? (pc[1] ? word[31:16] : word[15:0]) : i_data;
        assign ci_upper[p] = lookup_i ? word[31:16] : i_upper;
        assign want[2*p+1] = imiss[p] && !i_fill;
        always @(posedge clk) begin
            pc <= ci_addr[p];
            lookup_i <= ci_req[p] && ci_ext[p] && !reset && enabled[p];
            if (reset || !enabled[p] || i_fill)
                imiss[p] <= 0;
            // A retry concurrent with its own fill isn't a new miss.
            // Requeuing that line can starve the preceding line forever
            // when two CPUs fetch across line boundaries in lockstep.
            else if (!imiss[p] && lookup_i && !i_hit && !i_collision) begin
                imiss[p] <= 1;
                miss_addr[p] <= pc;
            end
        end

        reg lookup_d, merge;
        reg [3:0] offset;
        wire hit = lookup_d && d_hit;
        wire done = reply && !owner[0];
        wire accepting = !load[p] && !(replying && !owner[0]);
        wire take = cd_req[p] && !cd_write[p] && (accepting || cd_ready[p]);
        // The shared port can't reply until after a missed lookup.
        // Select the data alongside the tag check to shorten the path
        // from the tag RAM back to the CPU bypass network.
        wire [127:0] line = lookup_d ? d_line : result;
        wire [31:0] value = 32'(line >> {load_addr[p][3:0],3'b0});
        assign cd_data[p] = external[p] ? value : d_data;
        assign cd_ready[p] = hit || done;
        // A store can follow a hit immediately. Route its address
        // alongside the tag check. A miss suppresses the store and
        // routes the original load on the next cycle.
        assign route_load[p] = load[p] && !(lookup_d && cd_write[p]);
        // This CPU can only stall on a store. Give it the store port's
        // status directly instead of selecting a request kind across all
        // CPUs and routing the selected busy flag back to every MMU.
        assign cd_busy[p] = cd_write[p] && (!source[p] || filling ||
                                          (load[p] && !lookup_d) || d_store_busy);
        assign data_miss[p] = load[p] && !hit;
        // Include translation-only stores and failed SC probes. These
        // need a low busy signal even when the MMU suppresses cd_req.
        assign want[2*p] = (data_miss[p] && !done) || store_hint[p];

        always @(posedge clk) begin
            if (reset || !enabled[p]) begin
                lookup_d <= 0;
                load[p] <= 0;
            end else begin
                lookup_d <= take && cd_ext[p];
                if (take) begin
                    load[p] <= 1;
                    external[p] <= cd_ext[p];
                    load_addr[p] <= cd_addr[p];
                    load_size[p] <= cd_size[p];
                    merge <= cd_copy[p];
                end else if (cd_ready[p])
                    load[p] <= 0;
                if (load[p] && cd_ready[p] && load_size[p] == 3) begin
                    // A second line with an aligned first address only
                    // occurs for copy565.w. Snapshot all eight pixels
                    // before allowing a store that aliases either line.
                    offset <= load_addr[p][3:0];
                    if (!merge)
                        saved[p] <= line;
                    else if (offset == 0)
                        saved[p] <= {pack565(line), pack565(saved[p])};
                    else
                        saved[p] <= 128'({line, saved[p]} >> {offset,3'b0});
                end
            end
        end
`ifdef VERILATOR
        always @(posedge clk)
            if (!reset && enabled[p]) begin
                if (cd_busy[p] !== (cd_write[p] && (!source[p] || filling || route_load[p] || d_busy)))
                    $fatal(1, "store admission mismatch for CPU %d", p);
                if (hit && done)
                    $fatal(1, "two data replies for CPU %d", p);
                if (lookup_d && d_fill)
                    $fatal(1, "data lookup overlapped a fill for CPU %d", p);
                if (done && !writing && !load[p])
                    $fatal(1, "unexpected fill for CPU %d", p);
                if (replying && !d_ready && d_req && !d_busy)
                    $fatal(1, "replaced an outstanding request from CPU %d", p);
            end
`endif
    end
endmodule
