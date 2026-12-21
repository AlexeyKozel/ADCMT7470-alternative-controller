// ABI 2.4. All ports synchronous except the two physical inputs.
`timescale 1ns/1ps
module trigger_port #(parameter integer US=50) (
    input wire clk, rst, ext_i, line_i,
    input wire wr, input wire [4:0] wa, ra, input wire [31:0] data,
    input wire action_wr, result_format, input wire [7:1] op,
    output wire ok, output reg [31:0] rd,
    input wire [63:0] now,
    input wire ready, idle, pre_idle, launch_ok, revoke,
    input wire [31:0] report,
    output reg armed, output reg [31:0] plan,
    output wire [31:0] epoch, serial,
    output wire fire, managed, owned, pending, complete_o
);
    reg [31:0] mode, ac, tc, high_bytes, ad, td, ap, tp, ext_cfg, line_cfg;
    reg [31:0] ack_epoch, ack_serial;
    reg configured, served;
    reg [15:0] previous_tag;
    wire [2:0] state, wanted;
    wire [31:0] ext_epoch, line_epoch;
    wire ext_edge, line_edge, ext_ready, line_ready;
    wire start, complete, aa, at, stretch, stale_done, stale_source, rejected;
    wire [1:0] ignored;
    wire measuring = state==5;
    wire drain = state==6;
    assign managed = state!=0 || armed;
    assign owned = served;
    assign pending = measuring && !served && !armed;
    wire kill = configured && !drain && (revoke || !ready || report[2]);
    wire needs_ext = mode[2:0]==4 || mode[5:3]==4;
    wire needs_line = mode[2:0]==5 || mode[5:3]==5;
    wire inputs_ok = (!needs_ext || ext_ready) && (!needs_line || line_ready);
    wire [39:0] arm_period = {high_bytes[23:16],ap};
    wire [39:0] trig_period = {high_bytes[31:24],tp};
    wire cfg_valid = mode[31:9]==0 && mode[2:0]<=5 && mode[5:3]<=5 &&
        (mode[2:0]!=1 || arm_period!=0) && (mode[5:3]!=1 || trig_period!=0) &&
        (!needs_ext || (ext_cfg[15:0]!=0 && |ext_cfg[17:16])) &&
        (!needs_line || (line_cfg[15:0]!=0 && |line_cfg[17:16]));
    wire match_ticket = ack_epoch==epoch && ack_serial==serial;
    wire unlocked = state==0 && !armed && !report[0];
    wire [8:0] log_level;
    wire [31:0] log_drops;
    wire [191:0] log_head;
    // Keep the AFE state out of INIT -> wanted -> source -> launch.
    // These tentative actions exist only in IDLE, MEASURE and DRAIN,
    // where veto suppresses all their effects on the committing edge.
    wire pre_quiet = !report[0] && !report[2];
    wire commit_idle = pre_idle && idle;
    wire result_pre = measuring && served && match_ticket && pre_quiet && report[1] &&
                     result_format && data[15:0]==report[31:16];

    // Parallel action permissions. Do not feed the general AXI response
    // mux back through INIT -> wanted -> ARM. State is live at commit.
    wire result_ok = result_pre && commit_idle;
    wire load_pre = op[1] && unlocked && cfg_valid && pre_quiet;
    wire init_pre = configured && inputs_ok && pre_quiet &&
                        ((op[2] && state==0 && armed) ||
                         (op[7] && unlocked && report==0));
    wire source_pre = configured && !drain && ack_epoch==epoch;
    wire resume_pre = (op[5] || op[6]) && drain && ack_epoch==epoch &&
                      inputs_ok && pre_quiet && report==0;
    wire load_allowed = load_pre && commit_idle;
    wire init_allowed = init_pre && commit_idle;
    wire resume_allowed = resume_pre && commit_idle;
    wire source_allowed = source_pre && ready;
    // Compute requests before the cancel veto. Only trigger_core may see
    // speculative requests: its synchronous cancel branch overrides every
    // transition on this same edge. AXI, log, filters and ownership see commits.
    reg eligible;
    always @* begin
        eligible=0;
        case (wa)
            0,1,2,3,4,5,6,7: eligible=unlocked;
            8,9: eligible=unlocked && data[31:18]==0;
            10: eligible=load_allowed || init_allowed || resume_allowed ||
                         ((op[3] || op[4]) && source_allowed);
            11: eligible=configured && !drain && !armed && !served && idle && launch_ok &&
                   (!measuring || previous_tag==0 || data[15:0]!=previous_tag);
            12,13: eligible=1;
            14: eligible=result_ok;
            15: eligible=1;
            26: eligible=log_level!=0 && op[1];
            default: eligible=0;
        endcase
    end
    assign ok = eligible && !kill;
    wire apply = wr && ok;
    wire load_req = action_wr && load_allowed;
    wire init_req = action_wr && init_allowed;
    wire resume_req = action_wr && resume_allowed;
    wire load = load_req && !kill;
    wire init = init_req && !kill;
    wire resume = resume_req && !kill;
    wire bus_req = action_wr && op[3] && source_allowed;
    wire man_req = action_wr && op[4] && source_allowed;
    wire bus_event = bus_req && !kill;
    wire man_event = man_req && !kill;
    wire release_block = wr && wa==14 && result_ok && !kill;
    wire finish_req = wr && wa==14 && result_ok && !data[31];
    wire finish = finish_req && !kill;
    assign fire = armed && measuring && !served && idle && !kill && launch_ok;

    // Re-establish the baseline after cancellation and after every configuration load.
    wire filter_on = configured && !kill && !load;
    trigger_input ext_filter(.clk(clk),.rst(rst),.enable(filter_on && needs_ext),
        .pin_async(ext_i),.threshold(ext_cfg[15:0]),.positive(ext_cfg[16]),.negative(ext_cfg[17]),
        .epoch(epoch),.ready(ext_ready),.pulse(ext_edge),.pulse_epoch(ext_epoch));
    trigger_input line_filter(.clk(clk),.rst(rst),.enable(filter_on && needs_line),
        .pin_async(line_i),.threshold(line_cfg[15:0]),.positive(line_cfg[16]),.negative(line_cfg[17]),
        .epoch(epoch),.ready(line_ready),.pulse(line_edge),.pulse_epoch(line_epoch));

    wire [3:0] seen = {line_edge,ext_edge,man_event,bus_event};
    wire [3:0] fresh = {line_edge && line_epoch==epoch,ext_edge && ext_epoch==epoch,
                        action_wr && op[4] && source_pre,action_wr && op[3] && source_pre};
    wire [3:0] candidate = fresh & {wanted==5,wanted==4,wanted==3,wanted==2};
    // A speculative INIT may select an edge while RX blocks the write.
    // Log it as lost. ARM/TRIG already in progress still consume edges.
    wire [3:0] chosen = (drain || kill || (state==0 && !commit_idle)) ? 0 : candidate;
    wire [3:0] lost = seen & ~chosen;
    trigger_core #(.PARALLEL_SOURCES(1)) layers(.fresh(fresh),.clk(clk),.rst(rst),.cancel(kill),.veto(!commit_idle),
        .load(action_wr && load_pre),.init(action_wr && init_pre),
        .resume(action_wr && resume_pre),.resume_idle(op[6]),.resume_epoch(ack_epoch),
        .inputs_clear(inputs_ok),.afe_clear(pre_quiet),
        .arm_src(mode[2:0]),.trig_src(mode[5:3]),.arm_count(ac),.trig_count(tc),
        .arm_delay({high_bytes[7:0],ad}),.trig_delay({high_bytes[15:8],td}),
        .arm_period(arm_period),.trig_period(trig_period),.continuous(mode[6]),.single(mode[7]),
        .source_valid(!drain && |candidate),.source(wanted),.source_epoch(epoch),
        .done(wr && wa==14 && result_pre && !data[31]),.done_epoch(ack_epoch),.done_serial(ack_serial),
        .state(state),.epoch(epoch),.serial(serial),.wanted(wanted),
        .start(start),.complete(complete),.accepted_arm(aa),.accepted_trig(at),
        .stretch(stretch),.stale_done(stale_done),.stale_source(stale_source),
        .rejected(rejected),.ignored(ignored));

    reg [15:0] width_left;
    reg [15:0] flags;
    reg [63:0] last_event;
    wire [15:0] flags_set = {kill,fire,complete && width_left!=0,stretch,
                             chosen,lost,seen};
    assign complete_o = width_left!=0;
    wire prepare = apply && wa==11;
    wire [15:0] log_tag = prepare ? data[15:0] : armed ? plan[15:0] :
                          served ? report[31:16] : 16'd0;
    trigger_log journal(.clk(clk),.rst(rst),.pop(apply && wa==26),.now(now),
        .tag(log_tag),.sources({chosen,lost,seen}),
        .commits({finish,release_block && data[31],fire}),
        .control({resume && op[6],prepare,resume,init,load,kill}),
        .progress({stretch,start,at,aa}),.output_event({complete && width_left!=0,complete}),
        .state(state),.epoch(epoch),.serial(serial),.head(log_head),
        .level(log_level),.drops(log_drops));
    always @(posedge clk) begin
        if (rst) begin
            configured<=0; armed<=0; served<=0; plan<=0; previous_tag<=0;
            mode<=0; ac<=1; tc<=1; high_bytes<=0; ad<=0; td<=0; ap<=0; tp<=0;
            ext_cfg<=32'h10032; line_cfg<=32'h10032;
            ack_epoch<=0; ack_serial<=0; flags<=0; last_event<=0; width_left<=0;
        end else begin
            flags <= (flags & ~(apply && wa==15 ? data[15:0] : 16'd0)) | flags_set;
            if (|seen) last_event<=now;
            if (width_left!=0) width_left<=width_left-1'b1;
            if (complete && width_left==0) width_left<=mode[8] ? 100*US : 5*US;
            if (apply && wa<=9) configured<=0;
            if (load) configured<=1;
            if (apply) case (wa)
                0: mode<=data;
                1: ac<=data;
                2: tc<=data;
                3: high_bytes<=data;
                4: ad<=data;
                5: td<=data;
                6: ap<=data;
                7: tp<=data;
                8: ext_cfg<=data;
                9: line_cfg<=data;
                11: begin plan<=data; armed<=1; end
                12: ack_epoch<=data;
                13: ack_serial<=data;
                default: ;
            endcase
            if (fire) begin armed<=0; served<=1; end
            if (release_block) begin
                served<=0;
                previous_tag<=finish ? 0 : data[15:0];
            end
            if (kill) begin
                armed<=0; served<=0; previous_tag<=0;
            end
        end
    end

    always @* begin
        case (ra)
            0: rd=mode;
            1: rd=ac;
            2: rd=tc;
            3: rd=high_bytes;
            4: rd=ad;
            5: rd=td;
            6: rd=ap;
            7: rd=tp;
            8: rd=ext_cfg;
            9: rd=line_cfg;
            10: rd={22'd0,complete_o,inputs_ok,configured,pending,served,armed,start,state};
            11: rd=armed ? plan : 0;
            12: rd=epoch;
            13: rd=serial;
            15: rd={16'd0,flags};
            16: rd=last_event[31:0];
            17: rd=last_event[63:32];
            18: rd={23'd0,log_level};
            19: rd=log_drops;
            20: rd=log_head[31:0];
            21: rd=log_head[63:32];
            22: rd=log_head[95:64];
            23: rd=log_head[127:96];
            24: rd=log_head[159:128];
            25: rd=log_head[191:160];
            default: rd=32'hdeadbeef;
        endcase
    end
endmodule
