/* Valleyview SIMD4x2. g1..2 are four vs_2_0 constant vectors.
 * g3 is position, g4 is color, g5 (when present) holds TEXCOORD0. */
mov(8)  g120<1>UD  g0<4>UD                 { align16 WE_all 1Q };
mov(8)  g121<1>UD  0UD                     { align16 1Q };
dp4(8)  g122<1>.xF g3<4>F g1<0>F           { align16 1Q };
dp4(8)  g122<1>.yF g3<4>F g1.4<0>F         { align16 1Q };
dp4(8)  g122<1>.zF g3<4>F g2<0>F           { align16 1Q };
dp4(8)  g122<1>.wF g3<4>F g2.4<0>F         { align16 1Q };
mov(8)  g123<1>F   g4<4>F                  { align16 1Q };
mov(8)  g124<1>UD  0UD                     { align16 1Q };
send(8) null<1>F   g120<4>F  0x8a08c000
        urb MsgDesc: 0 write HWord interleave complete mlen 5 rlen 0 { align16 1Q EOT };
