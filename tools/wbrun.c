/* wbrun.c - test helper: start a program as if its icon were double-clicked on Workbench
 * (workbench.library V44+ OpenWorkbenchObject). Usage: wbrun <path>
 * Build: m68k-amigaos-gcc -O2 -noixemul -o out/wbrun tools/wbrun.c */
#include <exec/exec.h>
#include <dos/dos.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/wb.h>

struct Library *WorkbenchBase;

int main(int argc, char **argv)
{
    int rc = 20;
    if (argc < 2) { PutStr("usage: wbrun <path>\n"); return 20; }
    WorkbenchBase = OpenLibrary("workbench.library", 44);
    if (!WorkbenchBase) { PutStr("wbrun: needs workbench.library 44\n"); return 20; }
    if (OpenWorkbenchObjectA((STRPTR)argv[1], 0)) rc = 0;
    else PutStr("wbrun: OpenWorkbenchObject failed\n");
    CloseLibrary(WorkbenchBase);
    return rc;
}
