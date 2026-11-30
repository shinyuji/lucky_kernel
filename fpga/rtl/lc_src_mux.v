// lc_src_mux.v
// 샘플 값 선택: src_sel = 0 외부 입력, 1 counter8(샘플 번호 mod 256).
// sample은 조합 출력. packer가 sample_ce = 1인 클록에 이 값을 저장한다.
// cnt8은 sample_ce가 1인 클록이 끝날 때 +1 -> 세션 전체에서 byte n = n & 0xFF
`timescale 1ns / 1ps
`default_nettype none

module lc_src_mux (
    input  wire       clk,
    input  wire       rst,
    input  wire       clr,
    input  wire       sample_ce,
    input  wire       src_sel,
    input  wire [7:0] din_sync,
    output wire [7:0] sample
);

    reg [7:0] cnt8;

    always @(posedge clk) begin
        if (rst || clr)      cnt8 <= 8'd0;
        else if (sample_ce)  cnt8 <= cnt8 + 8'd1;
    end

    assign sample = src_sel ? cnt8 : din_sync;

endmodule

`default_nettype wire
