/* Valleyview SIMD4x2. g0 URB handles, g1..6 columns of W,V,P.
 * g7 = position (VF supplies 1.0 in W), g8 = normalized RGBA.
 * g120..124 send header, zero VUE indices, clip position, varying, padding. */
mov(8)  g120<1>UD  g0<4>UD                  { align16 WE_all 1Q };
mov(8)  g121<1>UD  0UD                      { align16 1Q };
dp4(8)  g9<1>.xF   g7<4>F   g1<0>F          { align16 1Q };
dp4(8)  g9<1>.yF   g7<4>F   g1.4<0>F        { align16 1Q };
dp4(8)  g9<1>.zF   g7<4>F   g2<0>F          { align16 1Q };
dp4(8)  g9<1>.wF   g7<4>F   g2.4<0>F        { align16 1Q };
dp4(8)  g10<1>.xF  g9<4>F   g3<0>F          { align16 1Q };
dp4(8)  g10<1>.yF  g9<4>F   g3.4<0>F        { align16 1Q };
dp4(8)  g10<1>.zF  g9<4>F   g4<0>F          { align16 1Q };
dp4(8)  g10<1>.wF  g9<4>F   g4.4<0>F        { align16 1Q };
dp4(8)  g122<1>.xF g10<4>F  g5<0>F          { align16 1Q };
dp4(8)  g122<1>.yF g10<4>F  g5.4<0>F        { align16 1Q };
dp4(8)  g122<1>.zF g10<4>F  g6<0>F          { align16 1Q };
dp4(8)  g122<1>.wF g10<4>F  g6.4<0>F        { align16 1Q };
mov(8)  g123<1>F   g8<4>F                   { align16 1Q };
mov(8)  g124<1>UD  0UD                      { align16 1Q };
send(8) null<1>F   g120<4>F  0x8a08c000
        urb MsgDesc: 0 write HWord interleave complete mlen 5 rlen 0 { align16 1Q EOT };
