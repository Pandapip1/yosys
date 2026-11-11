// 8-bit counter with clock enable and synchronous clear
module sclr_counter (input clk, en, clr, output reg [7:0] q);
    always @(posedge clk)
        if (en) begin
            if (clr) q <= 8'd0;
            else     q <= q + 8'd1;
        end
endmodule

// synchronous clear that overrides the enable
module sclr_over_en (input clk, en, clr, input [3:0] d, output reg [3:0] q);
    always @(posedge clk)
        if (clr)     q <= 4'd0;
        else if (en) q <= d;
endmodule
