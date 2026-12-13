!!ARBfp1.0
MOV R0, fragment.color;
TEX R1.x, R0.xxxx, texture[1], 2D;
TEX R1.y, R0.yyyy, texture[1], 2D;
TEX R1.z, R0.zzzz, texture[1], 2D;
MOV R1.w, R0.w;
MOV result.color, R1;
END
