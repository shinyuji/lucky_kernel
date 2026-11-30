// lc_bank_ctrl.v
// 뱅크별 FULL 장부와 쓰기/읽기 뱅크 교대.
//   bank_done(packer): full[wr_bank] <- 1, wr_bank 반전
//   tx_done(stream_tx): full[rd_bank] <- 0, rd_bank 반전
// 항상 A -> B -> A 순서라 청크 순서가 바뀌지 않는다.
// 같은 클록에 둘 다 와도 서로 다른 뱅크다(FULL 뱅크에는 쓰지 않으므로).
`timescale 1ns / 1ps
`default_nettype none

module lc_bank_ctrl (
    input  wire       clk,
    input  wire       rst,
    input  wire       clr,
    input  wire       bank_done,
    input  wire       tx_done,
    output reg        wr_bank,
    output reg        rd_bank,
    output wire       bank_full_wr,   // full[wr_bank]
    output wire       send_req,       // full[rd_bank]
    output wire [1:0] full_o
);

    reg [1:0] full;

    always @(posedge clk) begin
        if (rst || clr) begin
            full    <= 2'b00;
            wr_bank <= 1'b0;
            rd_bank <= 1'b0;
        end else begin
            if (bank_done) begin
                full[wr_bank] <= 1'b1;
                wr_bank       <= ~wr_bank;
            end
            if (tx_done) begin
                full[rd_bank] <= 1'b0;
                rd_bank       <= ~rd_bank;
            end
        end
    end

    assign bank_full_wr = full[wr_bank];
    assign send_req     = full[rd_bank];
    assign full_o       = full;

endmodule

`default_nettype wire
