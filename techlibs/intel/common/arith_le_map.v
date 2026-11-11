// $alu onto LE carry chains (synth_intel -carry): one arithmetic-mode LE per
// bit, as Quartus implements counters and adders.
`default_nettype none

(* techmap_celltype = "$alu" *)
module _80_intel_le_alu (A, B, CI, BI, X, Y, CO);
    parameter A_SIGNED = 0;
    parameter B_SIGNED = 0;
    parameter A_WIDTH = 1;
    parameter B_WIDTH = 1;
    parameter Y_WIDTH = 1;

    parameter _TECHMAP_CONSTMSK_CI_ = 0;
    parameter _TECHMAP_CONSTVAL_CI_ = 0;

    (* force_downto *)
    input [A_WIDTH-1:0] A;
    (* force_downto *)
    input [B_WIDTH-1:0] B;
    input CI, BI;
    (* force_downto *)
    output [Y_WIDTH-1:0] X, Y, CO;

    // narrow adders map at least as well into LUTs, where ABC can merge the
    // surrounding logic (measured on a USB device design: 4 is the break-even)
    wire _TECHMAP_FAIL_ = Y_WIDTH <= 4;

    (* force_downto *)
    wire [Y_WIDTH-1:0] A_buf, B_buf;
    \$pos #(.A_SIGNED(A_SIGNED), .A_WIDTH(A_WIDTH), .Y_WIDTH(Y_WIDTH)) A_conv (.A(A), .Y(A_buf));
    \$pos #(.A_SIGNED(B_SIGNED), .A_WIDTH(B_WIDTH), .Y_WIDTH(Y_WIDTH)) B_conv (.A(B), .Y(B_buf));

    (* force_downto *)
    wire [Y_WIDTH-1:0] AA = A_buf;
    (* force_downto *)
    wire [Y_WIDTH-1:0] BB = BI ? ~B_buf : B_buf;
    wire [Y_WIDTH:0] C;

    generate
        if (_TECHMAP_CONSTMSK_CI_ == 1) begin
            assign C[0] = _TECHMAP_CONSTVAL_CI_;
        end else begin
            // start of chain: carry-out = maj(CI, CI, 0) = CI
            \$__INTEL_LE_ARITH start (.A(CI), .B(CI), .CI(1'b0), .CO(C[0]));
        end
    endgenerate

    genvar i;
    generate for (i = 0; i < Y_WIDTH; i = i + 1) begin: slice
        \$__INTEL_LE_ARITH bit (.A(AA[i]), .B(BB[i]), .CI(C[i]), .SO(Y[i]), .CO(C[i+1]));
        // the chain itself isn't routable, so rebuild a carry-out in logic if used
        assign CO[i] = (AA[i] & BB[i]) | ((Y[i] ^ AA[i] ^ BB[i]) & (AA[i] | BB[i]));
    end endgenerate

    assign X = AA ^ BB;
endmodule
