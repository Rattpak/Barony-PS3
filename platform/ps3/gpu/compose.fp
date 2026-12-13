!!ARBfp1.0
TEX R0, fragment.texcoord[0], texture[0], 2D;
MUL R0, R0, fragment.color;
ADD result.color, R0, fragment.texcoord[1];
END
