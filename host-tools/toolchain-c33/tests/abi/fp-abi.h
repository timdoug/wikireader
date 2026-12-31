/* C33ext hard-float calls. Keep this pair freestanding so it can also
   be cross-linked before a target C library is available. */
struct single { float x; };
struct wide { double x; };
struct triple { double x; int tag; };

double slots (int, float, double, int, float, double, double, int, float,
              float, double, double, float, int, int, long long);
struct single boxed (int, struct wide, struct single);
struct triple indirect (int, double, int, float, int);
double variadic (double, float, double, ...);
double across (double (*)(double), double, double);
void overwrite (unsigned);
