// One instance per asynchronous EXT or LINE input. No assumed pin or polarity.
// Keep threshold, polarity and epoch stable while enabled.
`timescale 1ns/1ps
module trigger_input (
    input wire clk, rst, enable, pin_async,
    input wire [15:0] threshold,
    input wire positive, negative,
    input wire [31:0] epoch,
    output reg ready, level, pulse,
    output reg [31:0] pulse_epoch
);
    (* ASYNC_REG="TRUE" *) reg meta, sync;
    reg [1:0] filled;
    reg [15:0] count;
    reg candidate;
    always @(posedge clk) begin
        meta <= pin_async;
        sync <= meta;
        pulse <= 0;
        if (rst || !enable || threshold==0) begin
            filled<=0; count<=0; ready<=0; level<=0; candidate<=0; pulse_epoch<=0;
        end else begin
            filled<={filled[0],1'b1};
            if (filled[1]) begin
                candidate<=sync;
                if (ready && sync==level) count<=0;
                else if (threshold==1 || (candidate==sync && count==threshold-1'b1)) begin
                    // First stable level after rearm defines the baseline only.
                    if (ready && (sync ? positive : negative)) begin
                        pulse<=1;
                        pulse_epoch<=epoch;
                    end
                    ready<=1; level<=sync; count<=0;
                end else if (candidate!=sync) count<=1;
                else count<=count+1'b1;
            end
        end
    end
endmodule
