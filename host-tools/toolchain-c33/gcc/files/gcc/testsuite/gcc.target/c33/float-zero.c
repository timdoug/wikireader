/* { dg-do compile } */
/* { dg-options "-O2" } */

/* Both signs of binary32 zero have integer branch sequences,
   including on the original PE.  */
float eq (float x, float a, float b) { return x == 0.0f ? a : b; }
float ne (float x, float a, float b) { return x != -0.0f ? a : b; }
float ge (float x, float a, float b) { return x >= 0.0f ? a : b; }
float le (float x, float a, float b) { return x <= -0.0f ? a : b; }
float lt (float x, float a, float b) { return x < 0.0f ? a : b; }
float gt (float x, float a, float b) { return x > -0.0f ? a : b; }

/* { dg-final { scan-assembler-not {__(eq|ne|ge|le|lt|gt|unord)sf2} } } */
