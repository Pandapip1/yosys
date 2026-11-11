// Arithmetic-mode LE (one bit of a carry chain) as an ABC9 box, so ABC9 maps
// the surrounding logic while keeping the dedicated carry chain.  After ABC9
// each family's cells_map.v turns it into an lcell_comb in arithmetic mode.
// Delays are rough relative values (ps) for ABC9's timing-driven mapping.
(* abc9_box, lib_whitebox *)
module \$__INTEL_LE_ARITH (input A, B, (* abc9_carry *) input CI, output SO, (* abc9_carry *) output CO);
specify
    (A => SO) = 300;
    (B => SO) = 300;
    (CI => SO) = 200;
    (A => CO) = 300;
    (B => CO) = 300;
    (CI => CO) = 70;
endspecify
    assign SO = A ^ B ^ CI;
    assign CO = (A & B) | (CI & (A ^ B));
endmodule
