/* Plugin: loaded while the program runs, from a file by its FSSpec; uses LibA's data and the program's */
#include "mac.h"
extern int shared, a_ended; extern int a_add(int); extern int p_count;
static int mine = 1; int d_main(int x);
int d_next(void) { return mine++; }
int main(int x) { shared += 5; p_count++; return a_add(x); }
short init(struct initblock *b) { return b->where <= 1 && b->length > 100 || b->where == 0 ? 0 : -1; }
void term(void) { a_ended++; }
