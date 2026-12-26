/* SIMD8. g2..3 perspective barycentrics. RGBA coefficients at g4..5,
 * UV at g6. Unit zero reads a single 2D level at binding table slot 1. */
pln(8) g10<1>F g6<0,1,0>F   g2<8,8,1>F { align1 1Q };
pln(8) g11<1>F g6.4<0,1,0>F g2<8,8,1>F { align1 1Q };
send(8) g16<1>UW g10<8,8,1>UD 0x04420001
        sampler MsgDesc: sample SIMD8 Surface = 1 Sampler = 0 mlen 2 rlen 4 { align1 1Q };
pln(8) g12<1>F g4<0,1,0>F   g2<8,8,1>F { align1 1Q };
pln(8) g13<1>F g4.4<0,1,0>F g2<8,8,1>F { align1 1Q };
pln(8) g14<1>F g5<0,1,0>F   g2<8,8,1>F { align1 1Q };
pln(8) g15<1>F g5.4<0,1,0>F g2<8,8,1>F { align1 1Q };
mul.sat(8) g124<1>F g12<8,8,1>F g16<8,8,1>F { align1 1Q };
mul.sat(8) g125<1>F g13<8,8,1>F g17<8,8,1>F { align1 1Q };
mul.sat(8) g126<1>F g14<8,8,1>F g18<8,8,1>F { align1 1Q };
mul.sat(8) g127<1>F g15<8,8,1>F g19<8,8,1>F { align1 1Q };
sendc(8) null<1>UW g124<8,8,1>F 0x88031400
        render MsgDesc: RT write SIMD8 LastRT Surface = 0 mlen 4 rlen 0 { align1 1Q EOT };
