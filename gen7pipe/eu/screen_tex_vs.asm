/* Valleyview SIMD4x2, no constants. Already transformed XYZRHW in g1,
 * diffuse in g2. Preserve RHW for perspective interpolation at the SF. */
mov(8)  g120<1>UD  g0<4>UD                  { align16 WE_all 1Q };
mov(8)  g121<1>UD  0UD                      { align16 1Q };
mov(8)  g122<1>F   g1<4>F                   { align16 1Q };
mov(8)  g123<1>F   g2<4>F                   { align16 1Q };
mov(8)  g124<1>F   g3<4>F                   { align16 1Q };
send(8) null<1>F   g120<4>F  0x8a08c000
        urb MsgDesc: 0 write HWord interleave complete mlen 5 rlen 0 { align16 1Q EOT };
