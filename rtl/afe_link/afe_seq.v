
`timescale 1ns/1ps
module afe_seq (
    input wire clk, rst, clear, append, launch, cancel,
    input wire [31:0] data,
    input wire [23:0] gap,
    input wire full, evt_we, early_rx,
    input wire [31:0] evt,
    output wire append_ok, launch_ok, busy, failed_rx, push,
    output wire [31:0] report,
    output reg [31:0] cmd
);
    localparam LOAD=0, SEND=1, ARM=2, RX=3, DONE=4, FAILED=5, RESTORE=6, DRAIN=7;
    reg [2:0] state;
    reg [31:0] plan [0:23];
    reg [4:0] count, completed;
    reg [3:0] pc;
    reg [15:0] tag;
    // Keep the signal preceding the final P8. No extra conversion or DMA row.
    reg [7:0] first_phase, previous, last;
    reg return_ok, restore, reuse, early, broken, resume_route, edge_mode;
    reg paired [0:23];
    wire [3:0] pin = data[3:0], gain = data[7:4];
    wire pair_in = count!=0 && pin==8 && gain==last[7:4] &&
                   (last[3:0]==7 || last[3:0]==9 || last[3:0]==11);
    reg [2:0] echoes;
    wire [31:0] phase = plan[completed];
    wire [7:0] route = state==RESTORE ? previous : phase[7:0];
    assign append_ok = state==LOAD && count<24 &&
        ((pin==1 && gain==4) || pin==4 || pin==5 || pin==7 || pin==8 || pin==9 || pin==11) &&
        (gain==1 || gain==2 || gain==4);
    assign launch_ok = state==LOAD && count!=0 && data[31] &&
        data[30:24]==0 && data[20:16]==count && data[15:0]!=0 &&
        (!data[23] || data[21]) &&
        (!data[21] || return_ok) &&
        (!data[22] || (data[21] && first_phase==previous));
    assign busy = state==SEND || state==ARM || state==RX || state==RESTORE || state==DRAIN;
    assign report = {tag,3'd0,count,completed,state==FAILED,state==DONE,busy};
    wire trigger = evt_we && evt[31:24]==8'h02;
    wire response = evt_we && evt[31:24]==8'h10;
    assign failed_rx = busy && (early_rx || (trigger && state!=ARM) ||
        (response && (evt[16] || state!=RX || (early && !broken))) ||
        (evt_we && (evt[31:24]==8'h11 || evt[31:24]==8'h12)));
    // Queue the edge-sensitive disconnect and its 64 us gap behind ADTRG.
    // No second MARK or make command can enter the queue until valid ADDT.
    assign push = (state==SEND || state==RESTORE ||
                   ((state==ARM || state==RX) && pc>=14)) && !full && !cancel && !failed_rx;


    reg [15:0] fields;
    always @* begin
        case (route[3:0])
            1: fields=16'hc001;
            4: fields=16'ha008;
            5: fields=16'ha010;
            7: fields=16'h9040;
            8: fields=16'h9080;
            9: fields=16'h9100;
            11: fields=16'ha400;
            default: fields=16'h8000;
        endcase
        case (pc)
            0: cmd={8'h50,tag,3'b0,completed};
            1: cmd=32'h10001000;
            // 64 us idle at 50 MHz, including the break-before-make pair.
            2,4,6,8: cmd=32'h40000c80;
            3: cmd=32'h10001180;
            5: cmd={24'h100010,fields[7:0]};
            7: cmd={24'h100011,fields[15:8]};
            9: cmd={28'h1000130,route[7:4]};
            10: cmd={8'h40,phase[31:8]};
            11: cmd=32'h10007000;
            12: cmd={8'h40,gap};
            14: cmd=32'ha0001000;
            15: cmd=32'h40000c80;
            default: cmd=32'h20000000;
        endcase
    end

    always @(posedge clk) begin
        if (rst || clear) begin
            state<=LOAD; count<=0; completed<=0; tag<=0; pc<=0;
            return_ok<=0; restore<=0; reuse<=0; echoes<=0;
            early<=0; broken<=0; resume_route<=0; edge_mode<=0;
        end else if ((busy && (cancel || failed_rx)) ||
                     (state==LOAD && count!=0 && cancel)) begin
            state<=FAILED;
        end else case (state)
            LOAD: if (append) begin
                if (!count) first_phase<=data[7:0];
                previous<=last;
                last<=data[7:0];
                return_ok<=count<23 && pair_in;
                paired[count]<=pair_in;
                plan[count]<=data;
                count<=count+1'b1;
            end else if (launch) begin
                tag<=data[15:0];
                restore<=data[21]; reuse<=data[22];
                edge_mode<=data[23];
                state<=SEND;
            end
            SEND: if (push) begin
                if (pc==0 && reuse) begin pc<=10; reuse<=0; end
                else if (pc==0 && resume_route) begin pc<=3; resume_route<=0; end
                else if (pc==13) begin
                    pc<=edge_mode && paired[completed] ? 14 : 0;
                    early<=edge_mode && paired[completed];
                    broken<=0;
                    state<=ARM;
                end
                else pc<=pc+1'b1;
            end
            ARM,RX: begin
                if (push) pc<=pc+1'b1;
                if (trigger) state<=RX;
                if (state==RX && early && evt_we && evt[31:24]==8'h01) broken<=1;
                if (response) begin
                    completed<=completed+1'b1;
                    if (completed+1'b1!=count) begin
                        state<=SEND; pc<=0; resume_route<=early;
                    end else if (restore) begin
                        state<=RESTORE; pc<=early ? 3 : 1; echoes<=early ? 1 : 0;
                    end else state<=DONE;
                end
            end
            RESTORE,DRAIN: begin
                if (push) begin
                    if (pc==9) state<=DRAIN;
                    else pc<=pc+1'b1;
                end
                // Wait for wire completion, including under FIFO backpressure.
                if (evt_we && evt[31:24]==8'h01) begin
                    echoes<=echoes+1'b1;
                    if (echoes==4) state<=DONE;
                end
            end
            default: ;
        endcase
    end
endmodule
