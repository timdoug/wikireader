// Mapping hint for abc9: a buffer the mapper can't see through, with the
// time by which its input trails the flip-flop outputs. Yosys's Gowin
// library gives the block RAMs no clock-to-output time, so logic behind a
// tag compare would otherwise be mapped as deep as logic behind a register.
// late_unmap.v replaces each instance with a wire after mapping.
(* abc9_box, blackbox *)
module primer_late (input A, output Y);
    specify
        (A => Y) = 3000;
    endspecify
endmodule
