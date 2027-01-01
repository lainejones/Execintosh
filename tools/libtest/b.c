/* LibB: needed by LibA; the file has another name */
#include "mac.h"
extern int shared;
int b_base = 7, b_order; int *b_where = &shared;                       /* the address of LibA's data in our data */
int b_times(int x, int y) { return x * y + (*b_where - shared) + (TickCount() == -1); }
int b_far(int x) { return x - 1; }
short init(struct initblock *b) { b_order = 10; return 0; }
