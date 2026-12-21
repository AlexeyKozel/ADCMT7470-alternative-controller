// Passive tap, one record per eventful tick. No backpressure to the trigger engine.
`timescale 1ns/1ps
module trigger_log (
    input wire clk, rst, pop,
    input wire [63:0] now,
    input wire [15:0] tag,
    input wire [11:0] sources,
    input wire [2:0] commits,       // finish, retry, fire
    input wire [5:0] control,       // stop, arm plan, resume, init, load, kill
    // Outputs of trigger_core registered on the sampled edge.
    input wire [3:0] progress,     // stretch, start, accepted TRIG, accepted ARM
    input wire [1:0] output_event, // overlap, complete
    input wire [2:0] state,
    input wire [31:0] epoch, serial,
    output wire [191:0] head,
    output wire [8:0] level,
    output reg [31:0] drops
);
    reg [63:0] stamp;
    reg [15:0] tag_q, ordinal;
    reg [11:0] src_q;
    reg [2:0] commit_q;
    reg [5:0] ctrl_q;
    reg valid_q;
    wire full, empty;
    wire [31:0] flags = {2'd0,state,ctrl_q,output_event,commit_q,progress,src_q};
    wire emit = valid_q && |flags[26:0];
    wire [191:0] record = {stamp,serial,epoch,tag_q,ordinal,flags};

    always @(posedge clk) begin
        valid_q <= !rst;
        stamp <= now;
        tag_q <= tag;
        src_q <= sources;
        commit_q <= commits;
        ctrl_q <= control;
        if (rst) begin
            ordinal <= 0;
            drops <= 0;
        end else if (emit) begin
            ordinal <= ordinal + 1'b1;
            // bram_fifo cannot reuse the address freed by a simultaneous POP.
            if (full && !(&drops)) drops <= drops + 1'b1;
        end
    end
    bram_fifo #(.AW(8),.DW(192),.NEXT_HEAD(1)) queue(
        .clk(clk),.rst(rst),.flush(1'b0),.we(emit),.din(record),.re(pop),
        .dout(head),.empty(empty),.full(full),.level(level));
endmodule
