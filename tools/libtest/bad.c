/* Refuses: its initialisation fails */
extern int shared; short init(void) { shared += 1000; return -50; } int bad_x(void) { return 1; }
