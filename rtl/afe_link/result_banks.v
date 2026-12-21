// Two independently owned 2 KiB pages in a true dual-port block RAM.
// One 32-byte record per ADDT. One TLAST per managed plan, including short plans.
`timescale 1ns/1ps
module result_banks(
    input wire clk, rst, configure, enable, launch, cancel,
    input wire [6:0] count,
    input wire [31:0] epoch, serial,
    input wire evt_we,
    input wire [31:0] header, payload,
    input wire [63:0] stamp,
    output wire [31:0] status, receipt,
    output wire [63:0] data,
    output reg valid, last,
    input wire ready
);
    (* ram_style="block" *) reg [63:0] ram[0:511];
    reg [63:0] q;
    reg wr, rd, active, enabled, fault, have_start, have_mark;
    reg [1:0] sealed;
    reg [6:0] remaining;
    reg [7:0] end_word[0:1];
    reg [7:0] wa, ra;
    reg [2:0] beats;
    reg [255:0] sh;
    reg [31:0] gen, ticket, mark;
    reg [31:0] begin_tick;
    reg [15:0] completed;
    reg [6:0] length;
    reg bank;
    wire sending = sealed[rd];
    wire take = sending && (!valid || ready) && !(last && valid);
    wire finish = valid && ready && last;
    wire [31:0] delta = stamp[31:0] - begin_tick; // within one 32-bit ADDT deadline
    assign data = q;
    assign status = {24'd0,rd,wr,valid,sealed,fault,active,enabled};
    assign receipt = {completed,8'd0,bank,length};

    // No reset on memory or RAM data output. On stall both data and TLAST hold.
    always @(posedge clk) begin
        if (beats!=0) ram[{wr,wa}] <= sh[63:0];
        if (take) q <= ram[{rd,ra}];
    end

    always @(posedge clk) begin
        if (rst) begin
            wr<=0; rd<=0; active<=0; enabled<=0; fault<=0; sealed<=0;
            valid<=0; last<=0; beats<=0; wa<=0; ra<=0;
            completed<=0; length<=0; bank<=0; have_start<=0; have_mark<=0;
        end else begin
            if (configure && !active && sealed==0 && !valid) begin
                enabled<=enable;
                if (!enable) fault<=0;
            end
            if (finish) begin
                valid<=0; last<=0; sealed[rd]<=0;
                length<={1'b0,end_word[rd][7:2]}+1'b1;
                bank<=rd; completed<=completed+1'b1;
                rd<=!rd; ra<=0;
            end else if (take) begin
                valid<=1; last<=ra==end_word[rd]; ra<=ra+1'b1;
            end
            if (cancel && active) begin
                active<=0; beats<=0; wa<=0; fault<=1;
            end else if (launch && enabled) begin
                if (active || sealed[wr] || !count || count>64 || fault) fault<=1;
                else begin
                    active<=1; remaining<=count; wa<=0;
                    gen<=epoch; ticket<=serial; have_mark<=0; have_start<=0;
                end
            end else if (active) begin
                if (beats!=0) begin
                    sh<={64'd0,sh[255:64]};
                    beats<=beats-1'b1; wa<=wa+1'b1;
                    if (beats==1 && remaining==0) begin
                        end_word[wr]<=wa; sealed[wr]<=1; wr<=!wr; active<=0;
                    end
                end
                if (evt_we) case (header[31:24])
                    8'h05: begin mark<=payload; have_mark<=1; end
                    8'h13: begin begin_tick<=stamp[31:0]; have_start<=1; end
                    8'h10: begin
                        if (!have_mark || !have_start || beats!=0 || !remaining)
                            fault<=1;
                        else begin
                            sh<={delta[31:0],mark,ticket,gen,stamp,payload,header};
                            remaining<=remaining-1'b1; beats<=4;
                            have_mark<=0; have_start<=0;
                        end
                    end
                    default: ;
                endcase
            end
        end
    end
endmodule
