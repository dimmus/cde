/*
 * CDE - Common Desktop Environment
 *
 * Copyright (c) 1993-2012, The Open Group. All rights reserved.
 *
 * These libraries and programs are free software; you can
 * redistribute them and/or modify them under the terms of the GNU
 * Lesser General Public License as published by the Free Software
 * Foundation; either version 2 of the License, or (at your option)
 * any later version.
 *
 * These libraries and programs are distributed in the hope that
 * they will be useful, but WITHOUT ANY WARRANTY; without even the
 * implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR
 * PURPOSE. See the GNU Lesser General Public License for more
 * details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with these libraries and programs; if not, write
 * to the Free Software Foundation, Inc., 51 Franklin Street, Fifth
 * Floor, Boston, MA 02110-1301 USA
 */
/*                                                                      *
 * (c) Copyright 1993, 1994 Hewlett-Packard Company                     *
 * (c) Copyright 1993, 1994 International Business Machines Corp.       *
 * (c) Copyright 1993, 1994 Sun Microsystems, Inc.                      *
 * (c) Copyright 1993, 1994 Novell, Inc.                                *
 */

#include "TermHeader.h"
#include "TermPrimP.h"
#include "TermPrimBufferP.h"
#include "TermPrimDebug.h"
#include "TermPrimRenderP.h"
#include "TermPrimRenderFontSet.h"

typedef struct _TermFontSetRec {
    XFontSet fontSet;
    int ascent;
    int height;
    int width;
    int asciiWidth;             /* 0 unless printable ASCII has one advance */
} TermFontSetRec, *TermFontSet;

static void
FontSetRenderFunction(
    Widget		  w,
    TermFont		  font,
    Pixel		  fg,
    Pixel		  bg,
    unsigned long	  flags,
    int			  x,
    int			  y,
    unsigned char	 *string,
    int			  len
)
{
    DtTermPrimitiveWidget tw = (DtTermPrimitiveWidget) w;
    struct termData *tpd = tw->term.tpd;
    Display *display = XtDisplay(w);
    Window window = XtWindow(w);
    GC gc = tpd->renderGC.gc;
    TermFontSet termFontSet = (TermFontSet) font->fontInfo;
    const wchar_t *cells = (const wchar_t *) string;
    int width = len * tpd->cellWidth;
    int baseline = y + tpd->ascent;
    int col = 0;

    if (isDebugFSet('t', 1)) {
        XFillRectangle(display, window, gc, x, y, width, tpd->cellHeight);
        XSync(display, False);
        shortSleep(100000);
    }
    if (tpd->renderReverseGC.foreground != bg) {
        tpd->renderReverseGC.foreground = bg;
        XSetForeground(display, tpd->renderReverseGC.gc, bg);
    }
    XFillRectangle(display, window, tpd->renderReverseGC.gc,
            x, y, width, tpd->cellHeight);

    if (TermIS_SECURE(flags))
        fg = bg;
    if (tpd->renderGC.foreground != fg) {
        tpd->renderGC.foreground = fg;
        XSetForeground(display, gc, fg);
    }
    /* Xlib changes GCFont when drawing from a font set. */
    tpd->renderGC.fid = (Font) 0;

    while (col < len) {
        char text[256];
        int pos = x + col * tpd->cellWidth;
        int n = 0;

        /* Batch ASCII where the font set is known to match cell advances.
         * Everything else starts at its explicit cell position. */
        if (termFontSet->asciiWidth == tpd->cellWidth) {
            while (col < len && n < sizeof(text) &&
                    cells[col] >= 0x20 && cells[col] < 0x7f) {
                text[n++] = (char) cells[col++];
            }
        }
        if (!n) {
            wchar_t wc = cells[col++];

            if (wc == TermCELL_CONT || wc == L' ')
                continue;
            n = _DtTermUtf8Encode(wc, text);
        }
        Xutf8DrawString(display, window, termFontSet->fontSet, gc,
                pos, baseline, text, n);
        if (TermIS_OVERSTRIKE(flags)) {
            Xutf8DrawString(display, window, termFontSet->fontSet, gc,
                    pos + 1, baseline, text, n);
        }
    }
    if (TermIS_UNDERLINE(flags)) {
        XDrawLine(display, window, gc, x, y + tpd->cellHeight - 1,
                x + width - 1, y + tpd->cellHeight - 1);
    }
}

static void
FontSetDestroyFunction(
    Widget		  w,
    TermFont		  font
)
{
    (void) XtFree((char *) font->fontInfo);
    (void) XtFree((char *) font);
}

static void
FontSetExtentsFunction(
    Widget		  w,
    TermFont		  font,
    unsigned char	 *string,
    int			  len,
    int			 *widthReturn,
    int			 *heightReturn,
    int			 *ascentReturn
)
{
    TermFontSet termFontSet = (TermFontSet) font->fontInfo;

    if (widthReturn) {
	*widthReturn = len * termFontSet->width;
    }
    if (heightReturn) {
	*heightReturn = termFontSet->height;
    }
    if (ascentReturn) {
	*ascentReturn = termFontSet->ascent;
    }
    return;
}

TermFont
_DtTermPrimRenderFontSetCreate(
    Widget		  w,
    XFontSet		  fontSet
)
{
    TermFont termFont;
    TermFontSet termFontSet;
    XFontSetExtents *fontSetExtents;

    termFont = (TermFont) XtMalloc(sizeof(TermFontRec));
    termFont->renderFunction = FontSetRenderFunction;
    termFont->destroyFunction = FontSetDestroyFunction;
    termFont->extentsFunction = FontSetExtentsFunction;

    termFontSet = (TermFontSet) XtMalloc(sizeof(TermFontSetRec));
    termFontSet->fontSet = fontSet;
    fontSetExtents = XExtentsOfFontSet(fontSet);
    termFontSet->width = fontSetExtents->max_logical_extent.width;
    termFontSet->height = fontSetExtents->max_logical_extent.height;
    termFontSet->ascent = -fontSetExtents->max_logical_extent.y;
    termFont->fontInfo = (XtPointer) termFontSet;

    /* Check the width of printable ASCII for the batched render path. */
    {
        char c;

        termFontSet->asciiWidth = Xutf8TextEscapement(fontSet, "0", 1);
        for (c = ' '; c <= '~'; c++) {
            if (Xutf8TextEscapement(fontSet, &c, 1) != termFontSet->asciiWidth) {
                termFontSet->asciiWidth = 0;
                break;
            }
        }
    }

    return(termFont);
}
