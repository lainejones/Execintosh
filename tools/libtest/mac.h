/* mac.h - the little of Mac OS that the test uses */
typedef unsigned char Str[256]; typedef unsigned long ulong;
struct spec { short vref; long dir; unsigned char name[64]; } __attribute__((packed, aligned(2)));
struct initblock { long context, closure, connection, where; struct spec *file; ulong offset, length; unsigned char *name; long more; };
long TickCount(void); void *NewPtr(long n); void DisposePtr(void *p); short FSMakeFSSpec(short v, long d, const void *name, struct spec *s);
short GetSharedLibrary(const void *name, long arch, long flags, long *id, void *main, void *msg);
short GetDiskFragment(struct spec *s, ulong at, ulong len, const void *name, long flags, long *id, void *main, void *msg);
short GetMemFragment(void *p, ulong len, const void *name, long flags, long *id, void *main, void *msg);
short CloseConnection(long *id); short FindSymbol(long id, const void *name, void *addr, unsigned char *class); short CountSymbols(long id, long *n);
short GetIndSymbol(long id, long k, void *name, void *addr, unsigned char *class);
short Create(const void *name, short v, long creator, long type); short FSOpen(const void *name, short v, short *ref); short FSDelete(const void *name, short v);
short FSWrite(short ref, long *n, const void *p); short FSRead(short ref, long *n, void *p); short FSClose(short ref); short GetEOF(short ref, long *n);
