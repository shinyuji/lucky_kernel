// lc_sample_tick.v
// div 클록마다 sample_ce를 1 clk 낸다. 클록을 새로 만들지 않고 enable만 생성.
//   div = 10 -> 10 MHz (aclk 100 MHz 기준), div = 1 -> 매 클록(100 MHz)
//   div = 0 은 ctrl_fsm이 START 때 거부하지만, 들어와도 매 클록으로 동작
// cnt == 0 인 클록에 sample_ce = en. clr(INIT)로 cnt = 0 이므로
// FILL 첫 클록에 샘플 0이 찍힌다.
`timescale 1ns / 1ps
`default_nettype none

module lc_sample_tick (
    input  wire        clk,
    input  wire        rst,        // 동기 리셋, active-high
    input  wire        clr,        // INIT 1 clk
    input  wire        en,         // run (FILL, RUN)
    input  wire [15:0] div,        // INIT에서 래치된 SAMPLE_DIV
    output wire        sample_ce
);

    reg  [15:0] cnt;
    wire        wrap = ({1'b0, cnt} + 17'd1 >= {1'b0, div});

    always @(posedge clk) begin
        if (rst || clr) begin
            cnt <= 16'd0;
        end else if (en) begin
            if (wrap) cnt <= 16'd0;
            else      cnt <= cnt + 16'd1;
        end
    end

    assign sample_ce = en & (cnt == 16'd0);

endmodule

`default_nettype wire
