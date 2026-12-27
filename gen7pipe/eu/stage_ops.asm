/* Trusted single-instruction SIMD8 outputs. One row per j19_combine,
 * RGBA order. The sampler and the only RT write stay in modulate_ps.
 * g12..15 hold diffuse, g16..19 the sampled texture. */
/* T */
mov(8) g124<1>F g16<8,8,1>F { align1 1Q };
mov(8) g125<1>F g17<8,8,1>F { align1 1Q };
mov(8) g126<1>F g18<8,8,1>F { align1 1Q };
mov(8) g127<1>F g19<8,8,1>F { align1 1Q };
/* D */
mov(8) g124<1>F g12<8,8,1>F { align1 1Q };
mov(8) g125<1>F g13<8,8,1>F { align1 1Q };
mov(8) g126<1>F g14<8,8,1>F { align1 1Q };
mov(8) g127<1>F g15<8,8,1>F { align1 1Q };
/* D*T */
mul.sat(8) g124<1>F g12<8,8,1>F g16<8,8,1>F { align1 1Q };
mul.sat(8) g125<1>F g13<8,8,1>F g17<8,8,1>F { align1 1Q };
mul.sat(8) g126<1>F g14<8,8,1>F g18<8,8,1>F { align1 1Q };
mul.sat(8) g127<1>F g15<8,8,1>F g19<8,8,1>F { align1 1Q };
/* D+T */
add.sat(8) g124<1>F g12<8,8,1>F g16<8,8,1>F { align1 1Q };
add.sat(8) g125<1>F g13<8,8,1>F g17<8,8,1>F { align1 1Q };
add.sat(8) g126<1>F g14<8,8,1>F g18<8,8,1>F { align1 1Q };
add.sat(8) g127<1>F g15<8,8,1>F g19<8,8,1>F { align1 1Q };
/* T-D */
add.sat(8) g124<1>F g16<8,8,1>F -g12<8,8,1>F { align1 1Q };
add.sat(8) g125<1>F g17<8,8,1>F -g13<8,8,1>F { align1 1Q };
add.sat(8) g126<1>F g18<8,8,1>F -g14<8,8,1>F { align1 1Q };
add.sat(8) g127<1>F g19<8,8,1>F -g15<8,8,1>F { align1 1Q };
/* D-T */
add.sat(8) g124<1>F g12<8,8,1>F -g16<8,8,1>F { align1 1Q };
add.sat(8) g125<1>F g13<8,8,1>F -g17<8,8,1>F { align1 1Q };
add.sat(8) g126<1>F g14<8,8,1>F -g18<8,8,1>F { align1 1Q };
add.sat(8) g127<1>F g15<8,8,1>F -g19<8,8,1>F { align1 1Q };
/* D*D */
mul.sat(8) g124<1>F g12<8,8,1>F g12<8,8,1>F { align1 1Q };
mul.sat(8) g125<1>F g13<8,8,1>F g13<8,8,1>F { align1 1Q };
mul.sat(8) g126<1>F g14<8,8,1>F g14<8,8,1>F { align1 1Q };
mul.sat(8) g127<1>F g15<8,8,1>F g15<8,8,1>F { align1 1Q };
/* T*T */
mul.sat(8) g124<1>F g16<8,8,1>F g16<8,8,1>F { align1 1Q };
mul.sat(8) g125<1>F g17<8,8,1>F g17<8,8,1>F { align1 1Q };
mul.sat(8) g126<1>F g18<8,8,1>F g18<8,8,1>F { align1 1Q };
mul.sat(8) g127<1>F g19<8,8,1>F g19<8,8,1>F { align1 1Q };
/* D+D */
add.sat(8) g124<1>F g12<8,8,1>F g12<8,8,1>F { align1 1Q };
add.sat(8) g125<1>F g13<8,8,1>F g13<8,8,1>F { align1 1Q };
add.sat(8) g126<1>F g14<8,8,1>F g14<8,8,1>F { align1 1Q };
add.sat(8) g127<1>F g15<8,8,1>F g15<8,8,1>F { align1 1Q };
/* T+T */
add.sat(8) g124<1>F g16<8,8,1>F g16<8,8,1>F { align1 1Q };
add.sat(8) g125<1>F g17<8,8,1>F g17<8,8,1>F { align1 1Q };
add.sat(8) g126<1>F g18<8,8,1>F g18<8,8,1>F { align1 1Q };
add.sat(8) g127<1>F g19<8,8,1>F g19<8,8,1>F { align1 1Q };
/* 0 */
add.sat(8) g124<1>F g12<8,8,1>F -g12<8,8,1>F { align1 1Q };
add.sat(8) g125<1>F g13<8,8,1>F -g13<8,8,1>F { align1 1Q };
add.sat(8) g126<1>F g14<8,8,1>F -g14<8,8,1>F { align1 1Q };
add.sat(8) g127<1>F g15<8,8,1>F -g15<8,8,1>F { align1 1Q };
