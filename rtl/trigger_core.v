// Single 50 MHz domain. PS serializes configuration, INIT and source events.
// Timers are in ticks. Count 0 means unbounded repetition.
`timescale 1ns/1ps
module trigger_core #(parameter PARALLEL_SOURCES=0) (
    input wire [3:0] fresh,
    input wire clk, rst,
    input wire load, init, cancel, veto, resume, resume_idle, inputs_clear, afe_clear,
    input wire [31:0] resume_epoch,
    input wire [2:0] arm_src, trig_src,
    input wire [31:0] arm_count, trig_count,
    input wire [39:0] arm_delay, trig_delay, arm_period, trig_period,
    input wire continuous, single,
    input wire source_valid,
    input wire [2:0] source,
    input wire [31:0] source_epoch,
    input wire done,
    input wire [31:0] done_epoch, done_serial,
    output wire [2:0] wanted,
    output reg [2:0] state,
    output reg [31:0] epoch, serial,
    output reg start, complete, accepted_arm, accepted_trig, stretch,
    output reg stale_done, stale_source, rejected,
    output reg [1:0] ignored
);
    localparam IDLE=0, ARM=1, ARM_DELAY=2, TRIG=3, TRIG_DELAY=4, MEASURE=5, DRAIN=6;
    localparam IMM=0, TIM=1, BUS=2, MAN=3, EXT=4, LINE=5;
    reg configured, cont, sgl;
    reg [2:0] a_src, t_src;
    reg [31:0] a_last, t_last, groups, readings;
    reg a_bounded, t_bounded;
    reg [39:0] a_delay, t_delay, a_period, t_period;
    reg [39:0] a_left, t_left, delay_left;
    wire valid_cfg = arm_src<=LINE && trig_src<=LINE &&
                     (arm_src!=TIM || arm_period!=0) && (trig_src!=TIM || trig_period!=0);
    wire load_ok = load && state==IDLE && !cancel && !init && !resume && valid_cfg;
    wire last_read = t_bounded && readings==t_last;
    wire last_group = a_bounded && groups==a_last;
    wire valid_done = done && state==MEASURE && done_epoch==epoch && done_serial==serial;
    wire valid_source = source_valid && source_epoch==epoch && source>=BUS && source<=LINE;
    wire arm_immediate = a_src==IMM || a_src==TIM;
    wire trig_immediate = t_src==IMM || t_src==TIM;

    // Which external source can be consumed on this edge, before source arbitration?
    wire entering = state==IDLE && init && configured && !load && !resume;
    wire entering_trig = (state==ARM_DELAY && delay_left==1) ||
                         (a_delay==0 && ((entering && arm_immediate) ||
                         (state==ARM && a_src==TIM && a_left<=1)));
    assign wanted = entering_trig || state==TRIG ? t_src :
                    (entering || state==ARM) ? a_src : 3'd0;

    // Decode the counter independently of first_arm, reject and ns.
    // On DONE a delayed group retains the increment until ARM_DELAY ends.
    wire repeat_auto = arm_immediate && (a_src==IMM || a_left<=1);
    wire arm_timer = state==ARM && a_src==TIM && a_left<=1;
    wire arm_event = state==ARM && valid_source && !load && source==a_src;
    wire arm_delay_end = state==ARM_DELAY && delay_left==1;
    wire clear_after_last = last_group ? cont : (repeat_auto && a_delay==0);
    wire clear_waiting = arm_delay_end || (a_delay==0 && (arm_timer || arm_event));
    wire count_done = valid_done && !veto;
    // DRAIN is entered only on cancel, with readings already zero.
    // Neither RESUME nor a repeated veto can change that value.
    always @(posedge clk) begin
        if (rst || cancel || clear_waiting || (entering && !veto) ||
            (count_done && last_read && clear_after_last))
            readings <= 0;
        else if (count_done)
            readings <= readings + 1'b1;
    end

    // Parallel launch decode from the current state. Only an automatic ARM
    // or an expired ARM delay can pass the same edge on to a sourced TRIG.
    // Port mode presents the same epoch's edges BEFORE wanted arbitration.
    // ARM can consume a sourced edge only when it is not automatic.
    // Thus a sourced TRIG after automatic ARM never reuses an ARM edge.
    function match_edge;
        input [2:0] sel;
        input [3:0] events;
        begin
            match_edge = |(events & {sel==LINE,sel==EXT,sel==MAN,sel==BUS});
        end
    endfunction
    (* KEEP = "TRUE" *) wire arm_hit, trig_hit;
    assign arm_hit = PARALLEL_SOURCES ? match_edge(a_src,fresh) : valid_source && source==a_src;
    assign trig_hit = PARALLEL_SOURCES ? match_edge(t_src,fresh) : valid_source && source==t_src;
    wire via_arm = (entering || state==ARM) && !load && arm_hit &&
                   a_delay==0 && trig_immediate;
    wire via_trig = (entering_trig || state==TRIG) && !load && trig_hit;
    wire trig_due = t_src==IMM || (t_src==TIM && t_left<=1);
    wire resume_auto = state==DRAIN && resume && !init && !load &&
                       resume_epoch==epoch && inputs_clear && afe_clear &&
                       cont && configured && !resume_idle && arm_immediate;
    // MEASURE and DRAIN never consume a simultaneous source. A new group
    // resets the trigger period, a repeat in the same group respects it.
    wire next_group = last_group ? (cont && arm_immediate) : repeat_auto;
    wire after_done = valid_done && (last_read ?
                      (next_group && a_delay==0 && trig_immediate) : trig_due);
    wire immediate = via_arm || via_trig || after_done ||
                     (state==TRIG && t_src==TIM && t_left<=1) ||
                     (trig_immediate && (entering_trig || (resume_auto && a_delay==0)));
    wire launch = (state==TRIG_DELAY && delay_left==1) || (immediate && t_delay==0);
    // Keep cancellation on the committing edge. Veto applies only to
    // speculative INIT, DONE and RESUME, never to running timers.
    wire launch_commit = launch && !cancel &&
                         !(veto && (state==IDLE || state==MEASURE || state==DRAIN));
    always @(posedge clk) begin
        if (rst) begin serial<=0; start<=0; end
        else begin
            start<=launch_commit;
            if (launch_commit) serial<=serial+1'b1;
        end
    end

    reg [2:0] ns;
    reg [39:0] nd;
    reg [31:0] ng;
    reg new_arm, new_trig, first_arm, first_trig, use_source;
    reg aa, at, down, finish, late, reject;
    reg [1:0] drop;
    always @* begin
        ns=state; ng=groups;
        nd=delay_left==0 ? 0 : delay_left-1'b1;
        new_arm=0; new_trig=0; first_arm=0; first_trig=0;
        aa=0; at=0; down=0; finish=0; late=0; drop=0;
        reject=(load && !load_ok) || (init && (state!=IDLE || !configured || load || resume)) ||
               (resume && (state!=DRAIN || resume_epoch!=epoch || !inputs_clear || !afe_clear || init || load));
        // A source coinciding with DONE still sees MEASURE.
        use_source=valid_source && state!=MEASURE && state!=DRAIN && !load;
        if (entering) first_arm=1;
        if (state==DRAIN && resume && !reject) begin
            ns=IDLE;
            first_arm=cont && configured && !resume_idle;
        end
        if (valid_done) begin
            finish=!sgl || last_read;
            if (!last_read) new_trig=1;
            else begin
                ng=groups+1'b1;
                if (!last_group) new_arm=1;
                else begin ns=IDLE; first_arm=cont; end
            end
        end

        // Fixed order permits both zero delays without consuming a strobe twice.
        if (first_arm) begin ng=0; new_arm=1; end
        if (new_arm) begin
            ns=ARM;
            aa=arm_immediate && (first_arm || a_src==IMM || a_left<=1);
            late=a_src==TIM && !first_arm && a_left==0;
        end else if (arm_timer) aa=1;
        if (ns==ARM && use_source && source==a_src) begin aa=1; use_source=0; end
        if (aa) begin ns=ARM_DELAY; nd=a_delay; end
        down=(aa && a_delay==0) || arm_delay_end;
        if (down) begin first_trig=1; new_trig=1; end
        if (new_trig) begin
            ns=TRIG;
            at=trig_immediate && (first_trig || t_src==IMM || t_left<=1);
            if (t_src==TIM && !first_trig && t_left==0) late=1;
        end else if (state==TRIG && t_src==TIM && t_left<=1) at=1;
        if (ns==TRIG && use_source && source==t_src) begin at=1; use_source=0; end
        if (at) begin ns=TRIG_DELAY; nd=t_delay; end
        if (launch) ns=MEASURE;

        if (valid_source && state!=DRAIN && !(aa && source==a_src) && !(at && source==t_src)) begin
            if (t_src==source && (state==MEASURE || ns==TRIG || ns==TRIG_DELAY || ns==MEASURE))
                drop=1;
            else if (a_src==source) drop=2;
            else if (t_src==source) drop=1;
        end
    end

    // Only INIT can leave IDLE, only DONE can leave MEASURE. RX may
    // veto these writes without cancelling the session or stopping time.
    wire blocked = veto && (state==IDLE || state==MEASURE);
    always @(posedge clk) begin
        if (rst) begin
            configured<=0; cont<=0; sgl<=0;
            a_src<=0; t_src<=0; a_last<=0; t_last<=0; a_bounded<=0; t_bounded<=0;
            a_delay<=0; t_delay<=0; a_period<=0; t_period<=0;
        // An unconfigured port cannot issue cancel. A tentative LOAD
        // must not change the stored configuration on a blocked edge.
        end else if (load_ok && !veto) begin
            configured<=1; cont<=continuous; sgl<=single;
            a_src<=arm_src; t_src<=trig_src; // Compare against the zero-based limit during DONE.
            a_last<=arm_count-1'b1; t_last<=trig_count-1'b1;
            a_bounded<=|arm_count; t_bounded<=|trig_count;
            a_delay<=arm_delay; t_delay<=trig_delay; a_period<=arm_period; t_period<=trig_period;
        end
        // A vetoed RESUME stays in DRAIN without another epoch bump.
        // Active runs use only cancel: busy alone must never stop a timer.
        if (rst || cancel || (state==DRAIN && veto)) begin
            state<=rst ? IDLE : DRAIN;
            epoch<=rst ? 0 : epoch+(state!=DRAIN);
            groups<=0; a_left<=0; t_left<=0; delay_left<=0;
            complete<=0; accepted_arm<=0; accepted_trig<=0;
            stretch<=0; rejected<=0; ignored<=0; stale_source<=0; stale_done<=0;
        end else begin
            if (!blocked) begin
                state<=ns; groups<=ng;
            end
            delay_left<=blocked ? (delay_left==0 ? 0 : delay_left-1'b1) : nd;
            a_left<=down && !blocked ? a_period : (a_left==0 ? 0 : a_left-1'b1);
            t_left<=launch && !blocked ? t_period : (t_left==0 ? 0 : t_left-1'b1);
            complete<=finish && !blocked;
            accepted_arm<=aa && !blocked; accepted_trig<=at && !blocked;
            stretch<=late && !blocked; rejected<=reject && !blocked;
            ignored<=blocked ? 2'b00 : drop;
            stale_source<=!blocked && source_valid && (!valid_source || state==DRAIN);
            stale_done<=!blocked && done && !valid_done;
        end
    end
endmodule
