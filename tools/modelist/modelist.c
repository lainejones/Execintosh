#include <exec/types.h>
#include <graphics/displayinfo.h>
#include <proto/exec.h>
#include <proto/graphics.h>
#include <proto/cybergraphics.h>
#include <cybergraphx/cybergraphics.h>
#include <stdio.h>
struct Library *CyberGfxBase;
int main(void)
{
    ULONG id = INVALID_ID;
    CyberGfxBase = OpenLibrary("cybergraphics.library", 40);
    printf("cybergraphics: %s v%d\n", CyberGfxBase ? "yes" : "no", CyberGfxBase ? CyberGfxBase->lib_Version : 0);
    if (CyberGfxBase) {
        ULONG b = BestCModeIDTags(CYBRBIDTG_NominalWidth, 640, CYBRBIDTG_NominalHeight, 480, CYBRBIDTG_Depth, 8, TAG_DONE);
        printf("BestCModeID 640x480x8 -> %08lx\n", b);
    }
    printf("BestModeID 640x480x8 -> %08lx\n", BestModeID(BIDTAG_NominalWidth, 640, BIDTAG_NominalHeight, 480, BIDTAG_Depth, 8, TAG_DONE));
    while ((id = NextDisplayInfo(id)) != INVALID_ID) {
        struct NameInfo ni; struct DimensionInfo di;
        DisplayInfoHandle h = FindDisplayInfo(id);
        ni.Name[0] = 0;
        if (!h) continue;
        GetDisplayInfoData(h, (UBYTE *)&ni, sizeof ni, DTAG_NAME, id);
        if (!GetDisplayInfoData(h, (UBYTE *)&di, sizeof di, DTAG_DIMS, id)) continue;
        printf("%08lx %-36s %4d x %4d depth %2d%s\n", id, ni.Name, di.Nominal.MaxX - di.Nominal.MinX + 1,
               di.Nominal.MaxY - di.Nominal.MinY + 1, di.MaxDepth,
               CyberGfxBase && IsCyberModeID(id) ? " cyber" : "");
    }
    if (CyberGfxBase) CloseLibrary(CyberGfxBase);
    return 0;
}