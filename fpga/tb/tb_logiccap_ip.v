// tb_logiccap_ip.v
// logiccap_ip 통합 시험 (스스로 PASS/FAIL 판정)
//
//   - 청크를 64 word(256 B)로 줄여 빠르게 돌린다 (CHUNK_LOG2 = 6)
//   - counter8(SRC_SEL = 1)로 받은 바이트 n == n & 0xFF 인지 전부 검사
//   - TLAST 위치, AXIS 유지 규칙(TVALID=1 & TREADY=0이면 값 유지) 검사
//   - TREADY: 항상 1 / 무작위(약 75%) / 항상 0(DMA 멈춤 흉내)
//
// 시험 항목
//   T1 리셋값·레지스터 읽기/쓰기 (AW/W 따로 도착, WSTRB 부분 쓰기, 미사용 주소)
//   T2 연속 수집 12 패킷 (TREADY 무작위) + STOP -> IDLE, CHUNKS_SENT 일치
//   T3 IDLE에서 STOP -> 오류 없음
//   T4 재시작 -> 첫 beat = 0x03020100, CHUNKS_SENT 0부터
//   T5 수집 중 START / 설정 쓰기 -> BAD_COMMAND, 수집 계속, 설정 안 바뀜
//   T6 오버런 (TREADY = 0) -> STATE 5, OVERRUN, irq = 1 -> STOP -> IDLE
//   T7 잘못된 설정(CHANNEL_MASK = 0x0F)으로 START -> BAD_CONFIG, IDLE 유지
//   T8 오버런 뒤 재시작 -> 정상 수집
`timescale 1ns / 1ps

module tb_logiccap_ip;

    localparam integer CHUNK_LOG2 = 6;
    localparam integer WORDS      = (1 << CHUNK_LOG2);

    // 레지스터 주소
    localparam [11:0] R_IP_ID = 12'h000, R_ABI = 12'h004, R_CAPS = 12'h008,
                      R_ACLK  = 12'h00C, R_CHUNK = 12'h010, R_CONTROL = 12'h014,
                      R_DIV   = 12'h018, R_MASK = 12'h01C, R_SRC = 12'h020,
                      R_STATE = 12'h024, R_ERR = 12'h028, R_IRQ_STAT = 12'h02C,
                      R_IRQ_EN = 12'h030, R_CHUNKS = 12'h034, R_SCRATCH = 12'h048;

    // ---------------- 클록·리셋 ----------------
    reg aclk = 1'b0;
    always #5 aclk = ~aclk;          // 100 MHz
    reg aresetn = 1'b0;

    // ---------------- DUT 연결 ----------------
    reg  [11:0] awaddr = 0;  reg awvalid = 0;  wire awready;
    reg  [31:0] wdata  = 0;  reg [3:0] wstrb = 0; reg wvalid = 0; wire wready;
    wire [1:0]  bresp;       wire bvalid;      reg bready = 0;
    reg  [11:0] araddr = 0;  reg arvalid = 0;  wire arready;
    wire [31:0] rdata;       wire [1:0] rresp; wire rvalid; reg rready = 0;

    wire [31:0] tdata; wire [3:0] tkeep; wire tlast; wire tvalid;
    reg         tready = 1'b0;
    wire        irq;
    reg  [7:0]  din = 8'h00;

    logiccap_ip #(
        .C_ACLK_HZ  (100000000),
        .CHUNK_LOG2 (CHUNK_LOG2)
    ) dut (
        .aclk(aclk), .aresetn(aresetn),
        .s_axi_awaddr(awaddr), .s_axi_awvalid(awvalid), .s_axi_awready(awready),
        .s_axi_wdata(wdata), .s_axi_wstrb(wstrb), .s_axi_wvalid(wvalid), .s_axi_wready(wready),
        .s_axi_bresp(bresp), .s_axi_bvalid(bvalid), .s_axi_bready(bready),
        .s_axi_araddr(araddr), .s_axi_arvalid(arvalid), .s_axi_arready(arready),
        .s_axi_rdata(rdata), .s_axi_rresp(rresp), .s_axi_rvalid(rvalid), .s_axi_rready(rready),
        .m_axis_tdata(tdata), .m_axis_tkeep(tkeep), .m_axis_tlast(tlast),
        .m_axis_tvalid(tvalid), .m_axis_tready(tready),
        .irq(irq), .din(din)
    );

    // 외부 입력은 아무 값 (counter8 모드에서는 쓰지 않음)
    always @(posedge aclk) din <= $random;

    // ---------------- 결과 집계 ----------------
    integer errors = 0;
    task check;
        input        cond;
        input [8*96-1:0] msg;
        begin
            if (!cond) begin
                errors = errors + 1;
                $display("[%0t] FAIL: %0s", $time, msg);
            end
        end
    endtask

    // ---------------- AXI4-Lite 마스터 ----------------
    // aw_first_delay: W를 AW보다 몇 클록 늦게 줄지 (0이면 동시)
    task axi_write_ex;
        input [11:0] addr;
        input [31:0] data;
        input [3:0]  strb;
        input integer w_delay;      // W를 AW보다 몇 클록 늦게 줄지 (0이면 동시)
        integer n;
        reg aw_done, w_done, w_sent;
        begin
            @(posedge aclk);
            awaddr <= addr; awvalid <= 1'b1;
            aw_done = 1'b0; w_done = 1'b0; w_sent = 1'b0;
            if (w_delay == 0) begin
                wdata <= data; wstrb <= strb; wvalid <= 1'b1; w_sent = 1'b1;
            end
            n = 0;
            while (!(aw_done && w_done) && n < 1000) begin
                @(posedge aclk);
                n = n + 1;
                if (awvalid && awready) begin awvalid <= 1'b0; aw_done = 1'b1; end
                if (wvalid  && wready)  begin wvalid  <= 1'b0; w_done  = 1'b1; end
                if (!w_sent && n >= w_delay) begin
                    wdata <= data; wstrb <= strb; wvalid <= 1'b1; w_sent = 1'b1;
                end
            end
            check(aw_done && w_done, "axi_write: AW/W handshake timeout");
            awvalid <= 1'b0; wvalid <= 1'b0;
            bready <= 1'b1;
            n = 0;
            @(posedge aclk);
            while (!bvalid && n < 1000) begin @(posedge aclk); n = n + 1; end
            check(bvalid, "axi_write: no BVALID");
            check(bresp == 2'b00, "BRESP != OKAY");
            @(posedge aclk);
            bready <= 1'b0;
        end
    endtask

    task axi_write;
        input [11:0] addr;
        input [31:0] data;
        begin
            axi_write_ex(addr, data, 4'hF, 0);
        end
    endtask

    task axi_read;
        input  [11:0] addr;
        output [31:0] data;
        begin
            @(posedge aclk);
            araddr <= addr; arvalid <= 1'b1;
            @(posedge aclk);
            while (!arready) @(posedge aclk);
            arvalid <= 1'b0;
            rready  <= 1'b1;
            while (!rvalid) @(posedge aclk);
            data = rdata;
            check(rresp == 2'b00, "RRESP != OKAY");
            @(posedge aclk);
            rready <= 1'b0;
        end
    endtask

    task expect_reg;
        input [11:0] addr;
        input [31:0] exp;
        input [8*96-1:0] name;
        reg   [31:0] v;
        begin
            axi_read(addr, v);
            if (v !== exp) begin
                errors = errors + 1;
                $display("[%0t] FAIL: %0s = 0x%08h (expected 0x%08h)", $time, name, v, exp);
            end
        end
    endtask

    // ---------------- AXIS 수신기 + 검사기 ----------------
    // tready_mode: 0 항상 1, 1 무작위(약 75%), 2 항상 0
    integer tready_mode = 0;
    reg [15:0] lfsr = 16'hACE1;
    always @(posedge aclk) begin
        lfsr <= {lfsr[14:0], lfsr[15] ^ lfsr[13] ^ lfsr[12] ^ lfsr[10]};
        case (tready_mode)
            0: tready <= 1'b1;
            1: tready <= (lfsr[1:0] != 2'b00);
            default: tready <= 1'b0;
        endcase
    end

    integer exp_byte  = 0;     // 다음에 올 바이트 번호 (세션마다 0)
    integer beat_idx  = 0;     // 패킷 안 beat 번호
    integer pkts_rx   = 0;     // 세션 안 받은 패킷 수
    integer beats_rx  = 0;
    reg     check_on  = 1'b1;  // STOP 진행 중에는 유지 규칙 검사 끔

    reg        p_valid = 0, p_ready = 0, p_last = 0;
    reg [31:0] p_data  = 0;

    function [31:0] exp_word;
        input integer b;
        reg [7:0] b0, b1, b2, b3;
        begin
            b0 = b;     b1 = b + 1;
            b2 = b + 2; b3 = b + 3;
            exp_word = {b3, b2, b1, b0};
        end
    endfunction

    always @(posedge aclk) begin
        if (aresetn) begin
            // AXIS 유지 규칙
            if (check_on && p_valid && !p_ready) begin
                if (!tvalid)
                    begin errors = errors + 1; $display("[%0t] FAIL: TVALID dropped before handshake", $time); end
                else if (tdata !== p_data || tlast !== p_last)
                    begin errors = errors + 1; $display("[%0t] FAIL: TDATA/TLAST changed while TREADY=0", $time); end
            end
            if (tvalid && tready) begin
                if (tkeep !== 4'hF)
                    begin errors = errors + 1; $display("[%0t] FAIL: TKEEP != F", $time); end
                if (tdata !== exp_word(exp_byte))
                    begin errors = errors + 1;
                          $display("[%0t] FAIL: data 0x%08h (expected 0x%08h), packet %0d beat %0d",
                                   $time, tdata, exp_word(exp_byte), pkts_rx, beat_idx); end
                if (tlast !== (beat_idx == WORDS-1))
                    begin errors = errors + 1; $display("[%0t] FAIL: wrong TLAST position, beat %0d", $time, beat_idx); end
                exp_byte = exp_byte + 4;
                beats_rx = beats_rx + 1;
                if (tlast) begin
                    beat_idx = 0;
                    pkts_rx  = pkts_rx + 1;
                end else begin
                    beat_idx = beat_idx + 1;
                end
            end
            p_valid <= tvalid; p_ready <= tready; p_data <= tdata; p_last <= tlast;
        end
    end

    task new_session;
        begin
            exp_byte = 0; beat_idx = 0; pkts_rx = 0; beats_rx = 0;
        end
    endtask

    task wait_pkts;
        input integer n;
        input integer max_cycles;
        integer c;
        begin
            c = 0;
            while (pkts_rx < n && c < max_cycles) begin
                @(posedge aclk); c = c + 1;
            end
            check(pkts_rx >= n, "timeout waiting for packets");
        end
    endtask

    task wait_state;
        input [2:0]  st;
        input integer max_reads;
        reg   [31:0] v;
        integer k;
        begin
            k = 0; v = 32'hFFFF_FFFF;
            while (k < max_reads && v[2:0] != st) begin
                axi_read(R_STATE, v); k = k + 1;
            end
            if (v[2:0] != st) begin
                errors = errors + 1;
                $display("[%0t] FAIL: STATE %0d not reached (now %0d)", $time, st, v[2:0]);
            end
        end
    endtask

    // 드라이버 STOP 흉내: DMA 먼저 멈춤(TREADY = 0) -> CONTROL.STOP -> STATE 0 확인
    task do_stop;
        begin
            check_on    = 1'b0;
            tready_mode = 2;
            repeat (2) @(posedge aclk);
            axi_write(R_CONTROL, 32'h2);
            wait_state(3'd0, 20);
            repeat (4) @(posedge aclk);
            check(!tvalid, "TVALID != 0 after STOP");
            check_on = 1'b1;
        end
    endtask

    // ---------------- 시나리오 ----------------
    reg [31:0] v;
    integer    i;

    initial begin
        $display("==== tb_logiccap_ip start (CHUNK = %0d words) ====", WORDS);
        repeat (20) @(posedge aclk);
        aresetn <= 1'b1;
        repeat (5) @(posedge aclk);

        // ---------- T1 ----------
        $display("T1 reset values / registers");
        expect_reg(R_IP_ID,   32'h4C4B4C41, "IP_ID");
        expect_reg(R_ABI,     32'h00020000, "ABI_VERSION");
        expect_reg(R_CAPS,    32'h00000003, "CAPABILITIES");
        expect_reg(R_ACLK,    32'd100000000, "ACLK_HZ");
        expect_reg(R_CHUNK,   WORDS*4,      "CHUNK_BYTES");
        expect_reg(R_DIV,     32'd10,       "SAMPLE_DIV reset");
        expect_reg(R_MASK,    32'h000000FF, "CHANNEL_MASK reset");
        expect_reg(R_SRC,     32'd0,        "SRC_SEL reset");
        expect_reg(R_STATE,   32'd0,        "STATE reset");
        expect_reg(R_ERR,     32'd0,        "ERR_FLAGS reset");
        expect_reg(R_IRQ_EN,  32'd0,        "IRQ_ENABLE reset");
        expect_reg(R_CONTROL, 32'd0,        "CONTROL read");
        expect_reg(12'h100,   32'd0,        "unmapped address");
        check(irq == 1'b0, "irq != 0 after reset");
        axi_write_ex(R_SCRATCH, 32'hDEADBEEF, 4'hF, 3);   // W를 AW보다 3클록 늦게
        expect_reg(R_SCRATCH, 32'hDEADBEEF, "SCRATCH (AW/W split)");
        axi_write_ex(R_SCRATCH, 32'h000000AA, 4'b0001, 0); // 하위 바이트만
        expect_reg(R_SCRATCH, 32'hDEADBEAA, "SCRATCH (partial WSTRB)");

        // ---------- T2 ----------
        $display("T2 continuous capture, 12 packets, random TREADY");
        axi_write(R_DIV, 32'd4);              // 25 MHz 샘플 = 25 MB/s, AXIS 평균 약 300 MB/s
        axi_write(R_SRC, 32'd1);              // counter8
        axi_write(R_ERR, 32'h7);              // W1C
        axi_write(R_IRQ_STAT, 32'h1);
        axi_write(R_IRQ_EN, 32'h1);
        new_session; tready_mode = 1;
        axi_write(R_CONTROL, 32'h1);          // START
        wait_pkts(1, 20000);
        axi_read(R_STATE, v);
        check(v[2:0] == 3'd3, "STATE != RUN after first packet");
        wait_pkts(12, 200000);
        expect_reg(R_ERR, 32'd0, "ERR_FLAGS while running");
        check(irq == 1'b0, "irq while running normally");
        do_stop;
        axi_read(R_CHUNKS, v);
        check(v == pkts_rx, "CHUNKS_SENT != packets received");
        $display("   packets %0d, CHUNKS_SENT %0d", pkts_rx, v);

        // ---------- T3 ----------
        $display("T3 STOP in IDLE");
        axi_write(R_CONTROL, 32'h2);
        repeat (5) @(posedge aclk);
        expect_reg(R_STATE, 32'd0, "STATE after STOP in IDLE");
        expect_reg(R_ERR,   32'd0, "ERR_FLAGS after STOP in IDLE");

        // ---------- T4 ----------
        $display("T4 restart");
        new_session; check_on = 1'b1; tready_mode = 0;
        axi_write(R_CONTROL, 32'h1);
        wait_pkts(3, 50000);
        do_stop;
        axi_read(R_CHUNKS, v);
        check(v == pkts_rx, "restart: CHUNKS_SENT != packets received");

        // ---------- T5 ----------
        $display("T5 START / config write while running");
        new_session; tready_mode = 1;
        axi_write(R_CONTROL, 32'h1);
        wait_pkts(1, 20000);
        axi_write(R_CONTROL, 32'h1);          // 중복 START
        axi_write(R_DIV, 32'd7);              // 수집 중 설정 쓰기
        expect_reg(R_DIV, 32'd4, "SAMPLE_DIV changed while running");
        axi_read(R_ERR, v);
        check(v[2] == 1'b1, "no BAD_COMMAND after START while running");
        check(v[0] == 1'b0, "T5 unexpected OVERRUN");
        wait_pkts(3, 50000);                  // 수집 계속되는지
        do_stop;
        axi_write(R_ERR, 32'h7);
        expect_reg(R_ERR, 32'd0, "ERR_FLAGS after W1C");
        axi_write(R_IRQ_STAT, 32'h1);
        check(irq == 1'b0, "irq after W1C");

        // ---------- T6 ----------
        $display("T6 overrun (TREADY = 0)");
        new_session; tready_mode = 2; check_on = 1'b1;
        axi_write(R_CONTROL, 32'h1);
        wait_state(3'd5, 2000);
        axi_read(R_ERR, v);
        check(v[0] == 1'b1, "OVERRUN flag not set");
        axi_read(R_IRQ_STAT, v);
        check(v[0] == 1'b1, "IRQ_STATUS.ERR not set");
        check(irq == 1'b1, "irq != 1 after overrun");
        do_stop;
        axi_write(R_ERR, 32'h7);
        axi_write(R_IRQ_STAT, 32'h1);
        repeat (2) @(posedge aclk);
        check(irq == 1'b0, "irq after overrun cleanup");

        // ---------- T7 ----------
        $display("T7 START with bad config");
        axi_write(R_MASK, 32'h0F);
        axi_write(R_CONTROL, 32'h1);
        repeat (5) @(posedge aclk);
        expect_reg(R_STATE, 32'd0, "STATE after BAD_CONFIG");
        axi_read(R_ERR, v);
        check(v[1] == 1'b1, "BAD_CONFIG not set");
        axi_write(R_MASK, 32'hFF);
        axi_write(R_ERR, 32'h7);
        axi_write(R_IRQ_STAT, 32'h1);

        // ---------- T8 ----------
        $display("T8 restart after overrun");
        new_session; tready_mode = 1;
        axi_write(R_CONTROL, 32'h1);
        wait_pkts(6, 100000);
        do_stop;
        expect_reg(R_ERR, 32'd0, "T8 ERR_FLAGS");

        // ---------- 결과 ----------
        repeat (10) @(posedge aclk);
        if (errors == 0) $display("==== PASS: tb_logiccap_ip all tests passed ====");
        else             $display("==== FAIL: %0d errors ====", errors);
        $finish;
    end

    // iverilog: +vcd=파일명 을 주면 파형 저장
    reg [8*256-1:0] vcd_name;
    initial begin
        if ($value$plusargs("vcd=%s", vcd_name)) begin
            $dumpfile(vcd_name);
            $dumpvars(0, tb_logiccap_ip);
        end
    end

    // 전체 시간 제한
    initial begin
        #50_000_000;
        $display("==== FAIL: global timeout ====");
        $finish;
    end

endmodule
