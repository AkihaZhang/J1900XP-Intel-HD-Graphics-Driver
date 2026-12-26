/* SIMD8. Perspective pixel barycentrics at g2..3, one RGBA input
 * expanded by SF into four coefficient vectors at g4..5. */
pln(8) g124<1>F g4<0,1,0>F   g2<8,8,1>F { align1 1Q };
pln(8) g125<1>F g4.4<0,1,0>F g2<8,8,1>F { align1 1Q };
pln(8) g126<1>F g5<0,1,0>F   g2<8,8,1>F { align1 1Q };
pln(8) g127<1>F g5.4<0,1,0>F g2<8,8,1>F { align1 1Q };
sendc(8) null<1>UW g124<8,8,1>F 0x88031400
        render MsgDesc: RT write SIMD8 LastRT Surface = 0 mlen 4 rlen 0 { align1 1Q EOT };
