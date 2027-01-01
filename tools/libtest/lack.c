/* Lack: needs a function that LibA does not have */
extern int a_nothere(void); int lack_x(void) { return a_nothere(); }
