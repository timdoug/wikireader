int shared = 42;
int apply(int (*f)(int), int x) { return f(x); }
