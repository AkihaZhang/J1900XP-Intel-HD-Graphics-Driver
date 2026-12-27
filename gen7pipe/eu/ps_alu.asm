/* Register templates, never sent alone. Full SIMD8 operations on floats.
 * The encoder selects GRF indices and source negate bits. */
mov(8) g20<1>F g16<8,8,1>F { align1 1Q };
add(8) g20<1>F g16<8,8,1>F  g12<8,8,1>F { align1 1Q };
add(8) g20<1>F g16<8,8,1>F -g12<8,8,1>F { align1 1Q };
mul(8) g20<1>F g16<8,8,1>F  g12<8,8,1>F { align1 1Q };
mov.sat(8) g20<1>F g16<8,8,1>F { align1 1Q };
add.sat(8) g20<1>F g16<8,8,1>F  g12<8,8,1>F { align1 1Q };
add.sat(8) g20<1>F g16<8,8,1>F -g12<8,8,1>F { align1 1Q };
mul.sat(8) g20<1>F g16<8,8,1>F  g12<8,8,1>F { align1 1Q };
