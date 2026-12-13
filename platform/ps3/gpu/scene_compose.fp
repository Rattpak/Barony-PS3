!!ARBfp1.0
TEX R0, fragment.texcoord[0], texture[0], 2D;
MUL R0, R0, fragment.color;
ADD R0, R0, fragment.texcoord[1];
TEX R1.x, R0.xxxx, texture[1], 2D;
TEX R1.y, R0.yyyy, texture[1], 2D;
TEX R1.z, R0.zzzz, texture[1], 2D;
MOV R1.w, R0.w;
MOV result.color, R1;
END
