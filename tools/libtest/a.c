/* LibA: a file of its own. It needs LibB, and LibB needs it. */
#include "mac.h"
extern int b_times(int, int); extern int b_base; extern int b_order;
int shared = 100, a_order, a_file, a_ended; static int calls; static int zeros[3000];
int a_add(int x) { calls++; zeros[2999] += x; return x + shared; }
int a_calls(void) { return calls; }
int a_viab(int x) { return b_times(x, 3) + b_base; }                  /* a call to the other library, then our own TOC again */
int a_apply(int (*f)(int), int x) { return f(x) + calls * 1000; }     /* a routine of the program's */
int a_sum(int a, int b, int c, int d, int e, int f, int g, int h, int i, int j) { return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 9 * i + 10 * j; }
short init(struct initblock *b)
{
    a_order = b_order + 1;                                             /* LibB first */
    a_file = b->where == 1 && b->file->name[0] == 4 && b->file->name[4] == 'A' && b->name[0] == 4 && b->name[4] == 'A' && b->connection;
    return 0;
}
