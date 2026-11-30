// lc_stream_tx.v
// FULL 뱅크를 읽어 AXI4-Stream 패킷(2^CHUNK_LOG2 beat, 마지막 beat TLAST)으로 보낸다.
//
// 구조
//   읽기 발행 -> BRAM(지연 2) -> 4-entry FIFO -> AXIS
//   - 발행 조건(credit): fifo_cnt + 비행 중(v1+v2) < 4
//     -> TREADY가 계속 1이면 매 클록 1 beat, TREADY=0이면 FIFO가 차서 발행 멈춤
//   - TLAST 표시는 데이터와 함께 파이프라인을 탄다
//   - AXIS 출력은 FIFO 머리(head). TVALID = (fifo_cnt != 0)
//     FIFO는 pop 될 때까지 head가 바뀌지 않으므로 TDATA/TLAST가 유지된다
//
// 패킷 시작: pkt_open = 0 이고 send_req & allow_new 일 때. 시작 시 rd_bank를 래치.
// 패킷 끝  : TLAST handshake (tx_done) -> pkt_open = 0. bank_ctrl이 같은 클록에 rd_bank 반전.
// ERROR(allow_new = 0): 새 패킷은 시작하지 않지만, 진행 중 패킷은 TLAST까지 보낸다.
// flush(INIT, STOPPING): 발행·파이프라인·FIFO를 즉시 비우고 TVALID = 0.
//   (STOP은 드라이버가 DMA를 먼저 멈춘 뒤에만 쓴다는 약속이 전제)
`timescale 1ns / 1ps
`default_nettype none

module lc_stream_tx #(
    parameter integer CHUNK_LOG2 = 14
) (
    input  wire                  clk,
    input  wire                  rst,
    input  wire                  clr,          // INIT: chunks_sent = 0
    input  wire                  flush,
    input  wire                  send_req,     // full[rd_bank]
    input  wire                  allow_new,
    input  wire                  rd_bank,
    output wire [CHUNK_LOG2:0]   bram_raddr,
    input  wire [31:0]           bram_rdata,
    output wire [31:0]           m_axis_tdata,
    output wire [3:0]            m_axis_tkeep,
    output wire                  m_axis_tlast,
    output wire                  m_axis_tvalid,
    input  wire                  m_axis_tready,
    output wire                  tx_done,
    output wire                  tx_idle,
    output reg  [31:0]           chunks_sent
);

    localparam [CHUNK_LOG2-1:0] LAST_ADDR = {CHUNK_LOG2{1'b1}};

    // ---------------- 발행 ----------------
    reg                  pkt_open;     // 패킷 진행 중 (시작 ~ TLAST handshake)
    reg                  issued_all;   // 마지막 주소까지 발행함
    reg                  bank_l;       // 래치한 rd_bank
    reg [CHUNK_LOG2-1:0] rd_addr;

    // 파이프라인 유효 표시
    reg v1, v2;        // v1: rd1에 데이터, v2: bram_rdata에 데이터
    reg l1, l2;        // 각 단의 last 표시

    // FIFO
    reg [32:0] fifo [0:3];             // {last, data}
    reg [1:0]  wptr, rptr;
    reg [2:0]  fifo_cnt;

    wire [2:0] inflight = {2'b00, v1} + {2'b00, v2};
    wire       space    = (fifo_cnt + inflight) < 3'd4;
    wire       issue    = pkt_open && !issued_all && space && !flush;
    wire       start    = !pkt_open && send_req && allow_new && !flush;

    wire       pop      = m_axis_tvalid && m_axis_tready;
    wire       push     = v2;
    wire [32:0] head    = fifo[rptr];

    assign bram_raddr    = {bank_l, rd_addr};
    assign m_axis_tvalid = (fifo_cnt != 3'd0);
    assign m_axis_tdata  = head[31:0];
    assign m_axis_tlast  = head[32];
    assign m_axis_tkeep  = 4'hF;
    assign tx_done       = pop && head[32];
    assign tx_idle       = !pkt_open && !v1 && !v2 && (fifo_cnt == 3'd0);

    // 발행 제어
    always @(posedge clk) begin
        if (rst || flush) begin
            pkt_open   <= 1'b0;
            issued_all <= 1'b0;
            bank_l     <= 1'b0;
            rd_addr    <= {CHUNK_LOG2{1'b0}};
        end else begin
            if (start) begin
                pkt_open   <= 1'b1;
                issued_all <= 1'b0;
                bank_l     <= rd_bank;
                rd_addr    <= {CHUNK_LOG2{1'b0}};
            end else begin
                if (issue) begin
                    rd_addr <= rd_addr + 1'b1;
                    if (rd_addr == LAST_ADDR)
                        issued_all <= 1'b1;
                end
                if (tx_done)
                    pkt_open <= 1'b0;
            end
        end
    end

    // 파이프라인 (BRAM 지연 2 clk에 맞춤)
    always @(posedge clk) begin
        if (rst || flush) begin
            v1 <= 1'b0; v2 <= 1'b0;
            l1 <= 1'b0; l2 <= 1'b0;
        end else begin
            v1 <= issue;
            l1 <= issue && (rd_addr == LAST_ADDR);
            v2 <= v1;
            l2 <= l1;
        end
    end

    // FIFO
    always @(posedge clk) begin
        if (rst || flush) begin
            wptr     <= 2'd0;
            rptr     <= 2'd0;
            fifo_cnt <= 3'd0;
        end else begin
            if (push) begin
                fifo[wptr] <= {l2, bram_rdata};
                wptr       <= wptr + 2'd1;
            end
            if (pop)
                rptr <= rptr + 2'd1;
            case ({push, pop})
                2'b10:   fifo_cnt <= fifo_cnt + 3'd1;
                2'b01:   fifo_cnt <= fifo_cnt - 3'd1;
                default: fifo_cnt <= fifo_cnt;
            endcase
        end
    end

    // 보낸 청크 수
    always @(posedge clk) begin
        if (rst || clr)    chunks_sent <= 32'd0;
        else if (tx_done)  chunks_sent <= chunks_sent + 32'd1;
    end

endmodule

`default_nettype wire
