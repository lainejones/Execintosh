# Photoshop 4.0 checklist

Everyday tasks, each run in Execintosh and compared with the same steps in Basilisk II
(Mac OS 8.0, the `MacOS80-ps4.hfv` disk). Result: **ok**, **diff** (works, looks or acts
differently), **fail** (doesn't work), or **–** (not run yet). "fixed" = it failed and was fixed.

## Already covered

| # | Task | Result |
|---|------|--------|
| 0.1 | Start with plug-ins, Filter menu complete | ok |
| 0.2 | File > New, OK click | ok |
| 0.3 | Save / Open with Photoshop's own dialogs, folders, Show All Files | ok |
| 0.4 | Filters with preview (Clouds, Crystallize) | ok |
| 0.5 | Pencil at 100 % | ok |
| 0.6 | Pencil at 66.7 % (rows left out by the reduced view) | open: strokes land on image rows floor(1.5 x screen row) (right, checked at 100 %), the reduced view shows image rows 0, 2, 3, 5...; so every second stroke is hidden until zoomed. No Fix* traps and no SANE rounding in that path (Photoshop's own integer code). Not yet compared with Basilisk at the same image size (the earlier comparison used 454x340 there, 504x360 here) |

## A. Painting and selections

| # | Task | Result |
|---|------|--------|
| A1 | Paintbrush stroke | ok |
| A2 | Rectangular marquee, Delete clears to background | ok |
| A3 | Edit > Undo | ok |
| A4 | Copy, Paste (new layer) | ok |
| A5 | Move tool drags the pasted layer | ok |
| A6 | Image > Adjust > Invert | ok |
| A7 | Eraser | ok |
| A8 | Paint bucket | ok |
| A9 | Gradient tool | ok |
| A10 | Magic wand selection | ok |
| A10b | Lasso selection | ok |
| A11 | Menu title after a Command-key shortcut | fixed: stayed highlighted (TheMenu $A26 not kept) |

## B. Dialogs and menus

| # | Task | Result |
|---|------|--------|
| B1 | Levels (Cmd-L) | ok |
| B2 | Image Size | ok |
| B3 | Rotate Canvas 90° CW | ok |
| B4 | Type tool: dialog, typing, OK | fixed: empty Font popup (AppendResMenu), junk after the text (TE handle size), no text in the image (FontMetrics, 1-bit GWorld) |
| B4b | Type dialog: default font, popup width | fixed: started on Chicago (ApFontID was 1, GetFontName(applFont) empty). The popup is narrower than in Basilisk only because Execintosh lists 7 fonts and Mac OS 8 has longer names |
| B5 | Color picker (click the foreground swatch) | ok |
| B6 | Preferences (Cmd-K) | ok |
| B7 | Page Setup / Print dialog | not supported: Execintosh has no printing, nothing opens |

## C. Palettes, views, documents

| # | Task | Result |
|---|------|--------|
| C1 | Layers palette: names, selected layer | fixed: selected name missing, names right-aligned (TEUpdate erase, teFlushLeft) |
| C1b | Navigator palette zoom row; palette and toolbox positions | fixed: hidden windows had filled-in regions, so Photoshop did not measure its palette frames: everything sat 13 pixels high, title bars under the menu bar, the zoom row covered |
| C2 | Swatches palette: tab opens, clicking a swatch sets the foreground | ok |
| C3 | Zoom in / out (Cmd-= / Cmd--), Hand tool scrolls at 200 % | ok |
| C4 | Two documents, Window menu lists both | ok |
| C4b | Close the front document: the other becomes active | fixed: stayed grey (HideWindow of a highlighted window behind the palettes) |
| C5 | Save as TIFF and PICT (options dialogs), reopen the TIFF | ok |
| C5b | Save over an existing name | fixed: no "Replace existing?" alert, the file was overwritten silently |
| C6 | Close with unsaved changes (Don't Save / Cancel) | fixed: alert at the top of the screen, no frame or icon, image drawn over it (placement word, deactivate, SetOrigin flattened the visRgn) |

## Test notes

- Execintosh runs: `run3.ps1` (own Copperline rig), `SCRIPT=` items; `shot` takes a screenshot at
  that moment (named by the Mac's TickCount). Coordinates are Mac screen pixels.
- Layer thumbnails show a dotted placeholder for a moment while Photoshop renders them; a shot
  taken then is not a bug.
