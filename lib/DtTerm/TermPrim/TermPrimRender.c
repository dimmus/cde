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
 * (c) Copyright 1993, 1994, 1996 Hewlett-Packard Company               *
 * (c) Copyright 1993, 1994, 1996 International Business Machines Corp. *
 * (c) Copyright 1993, 1994, 1996 Sun Microsystems, Inc.                *
 * (c) Copyright 1993, 1994, 1996 Novell, Inc.                          *
 * (c) Copyright 1996 Digital Equipment Corporation.			*
 * (c) Copyright 1996 FUJITSU LIMITED.					*
 * (c) Copyright 1996 Hitachi.						*
 */

#include "TermHeader.h"
#include "TermPrimDebug.h"
#include "TermPrimP.h"
#include "TermPrimI.h"
#include "TermPrimData.h"
#include "TermPrimLineDraw.h"
#include "TermPrimBufferP.h"
#include "TermPrimRender.h"
#include "TermPrimRenderP.h"
#include "TermPrimUtf8.h"
#include "TermPrimSelect.h"
#include "TermPrimSelectP.h"
#include "TermPrimMessageCatI.h"
#include <limits.h>
#include <string.h>
#include <wchar.h>

#ifdef	DKS
void
_termSetRenderFont(Widget w, TermFont *termFont)
{
    DtTermPrimitiveWidget tw = (DtTermPrimitiveWidget) w;
    struct termData *tpd = tw->term.tpd;
    int i;

    /* DKS: ** alert ** alert ** alert ** alert ** alert **
     *
     *	    The following opens up a memory leak that needs to be closed.
     *	    we need to free up both the list and any created entries...
     */

    /* do initialization... */
    if (!tpd->renderTermFontsNum) {
	tpd->renderTermFontsNum = 4;
	tpd->renderTermFonts = (TermFont **) malloc((unsigned)
		tpd->renderTermFontsNum * sizeof(TermFont *));
	(void) memset(tpd->renderTermFonts, '\0',
		tpd->renderTermFontsNum * sizeof(TermFont *));
    }

    /* replace the font if we already have one defined, else add it... */
    for (i = 0; i < tpd->renderTermFontsNum; i++) {
	if (tpd->renderTermFonts[i] && (tpd->renderTermFonts[i]->id ==
		termFont->id))
	    /* found an existing font with this id... */
	    break;
    }

    if (i >= tpd->renderTermFontsNum) {
	/* we didn't find one, so let's add this one to the list... */
	for (i = 0; i < tpd->renderTermFontsNum; i++) {
	    if (!tpd->renderTermFonts[i])
		break;
	}

	/* check for list full... */
	if (i >= tpd->renderTermFontsNum) {
	    (void) fprintf(stderr,
		    "setRenderFont: list full can't add font to widget 0x%lx\n",
		    w);
	}

	/* we found an empty spot and need to malloc storage... */
	tpd->renderTermFonts[i] = (TermFont *) malloc(sizeof(TermFont));
	/* we don't need to initialize it as we will do a copy below... */
    }

    (void) memcpy(tpd->renderTermFonts[i], termFont, sizeof(TermFont));
    if ((0 == tpd->cellWidth) || ('@' == termFont->id)) {
	tpd->cellWidth = termFont->width;
	tpd->cellHeight = termFont->height;

	tw->term.widthInc = termFont->width;
	tw->term.heightInc = termFont->height;
	tw->term.ascent = termFont->ascent;
    }
}
#endif	/* DKS */

/* rings closer together than this are ignored (a "yes ^G" or a binary
 * catted by mistake would otherwise keep the server busy beeping or
 * flashing).  This is xterm's default bellSuppressTime...
 */
#define	BELL_SUPPRESS_MS	200
/* how long the visual bell keeps the screen flashed... */
#define	VISUAL_BELL_MS		100

/* XOR the text area with fg ^ bg, which swaps the foreground and
 * background colours...
 */
static void
flashTextArea(Widget w)
{
    DtTermPrimitiveWidget tw = (DtTermPrimitiveWidget) w;
    struct termData *tpd = tw->term.tpd;

    /* the speed of this operation is not critical, so we will just
     * use the standard text rendering GC and restore it after we
     * are done...
     */
    if (tpd->renderGC.foreground !=
	    (tw->primitive.foreground ^ tw->core.background_pixel)) {
	tpd->renderGC.foreground =
		tw->primitive.foreground ^ tw->core.background_pixel;
	(void) XSetForeground(XtDisplay(w), tpd->renderGC.gc,
		tpd->renderGC.foreground);
    }
    (void) XSetFunction(XtDisplay(w), tpd->renderGC.gc, GXxor);
    (void) XFillRectangle(XtDisplay(w),		/* Display		*/
	    XtWindow(w),			/* Drawable		*/
	    tpd->renderGC.gc,			/* GC			*/
	    tpd->offsetX,			/* x			*/
	    tpd->offsetY,			/* y			*/
	    tw->term.columns * tpd->cellWidth,	/* width		*/
	    tw->term.rows * tpd->cellHeight);	/* height		*/
    /* restore the GC... */
    (void) XSetFunction(XtDisplay(w), tpd->renderGC.gc, GXcopy);
}

/* the visual bell has been showing for VISUAL_BELL_MS.  Repaint the text
 * area from the buffer (rather than XOR it back: text may have been
 * painted or scrolled in the meantime), the way an expose would...
 */
/*ARGSUSED*/
static void
visualBellTimeout(XtPointer client_data, XtIntervalId *id)
{
    Widget w = (Widget) client_data;
    DtTermPrimitiveWidget tw = (DtTermPrimitiveWidget) w;
    struct termData *tpd = tw->term.tpd;
    Boolean cursorWasOn = (CURSORoff != tpd->cursorState);

    tpd->bellTimerId = (XtIntervalId) 0;
    if (!XtIsRealized(w) || !tpd->termBuffer) {
	return;
    }
    (void) _DtTermPrimCursorOff(w);
    (void) _DtTermPrimExposeText(w, tpd->offsetX, tpd->offsetY,
	    tw->term.columns * tpd->cellWidth,
	    tw->term.rows * tpd->cellHeight, False);
    if (cursorWasOn) {
	(void) _DtTermPrimCursorOn(w);
    }
}

void
_DtTermPrimBell(Widget w)
{
    DtTermPrimitiveWidget tw = (DtTermPrimitiveWidget) w;
    struct termData *tpd = tw->term.tpd;
    unsigned long now;

    /* rate limit... */
    now = _DtTermPrimMonotonicMs();
    if (tpd->bellMs && (now - tpd->bellMs < BELL_SUPPRESS_MS)) {
	return;
    }
    tpd->bellMs = now;

    if (tw->term.visualBell) {
	if (tpd->bellTimerId || !XtIsRealized(w) || !tpd->renderGC.gc) {
	    /* still flashing, or nothing to flash yet... */
	    return;
	}

	/* flash what is really in the buffer... */
	(void) _DtTermPrimRenderFlushDirty(w);

	/* flash the screen now and repaint it when the flash is over (we
	 * used to flash it twice with an XSync after each, which is two
	 * round trips and too quick to see on a local server)...
	 */
	(void) flashTextArea(w);
	tpd->bellTimerId = XtAppAddTimeOut(XtWidgetToApplicationContext(w),
		VISUAL_BELL_MS, visualBellTimeout, (XtPointer) w);
    } else {
	(void) XBell(XtDisplay(w), 0);
    }
}

/* the widget is being destroyed... */
void
_DtTermPrimBellDestroy(Widget w)
{
    struct termData *tpd = ((DtTermPrimitiveWidget) w)->term.tpd;

    if (tpd->bellTimerId) {
	(void) XtRemoveTimeOut(tpd->bellTimerId);
	tpd->bellTimerId = (XtIntervalId) 0;
    }
}

/*
** Deferred rendering.
**
** While output is processed in jump scroll mode, readPty() sets
** tpd->deferRender, and _DtTermPrimRefreshText() only records the area
** it was asked to paint as a span of dirty columns in each row.  The
** spans are painted by _DtTermPrimRenderFlushDirty() once per frame: when
** the cursor is turned back on, before anything is moved with a copy
** area, and when a frame is due while output keeps coming.  Text that is
** overwritten several times within a frame (progress bars, spinners,
** full screen applications redrawing a line piece by piece) is then
** drawn once.
**
** The spans are in screen coordinates, so they are only valid as long
** as nothing moves on the screen.  When a jump scroll is queued, they
** are turned into scrollRefreshRows flags (which are scrolled along with
** the queued scroll) by _DtTermPrimRenderDirtyToRefreshRows().  While a
** jump scroll is queued, the scrollRefreshRows flags are used instead,
** so there are never spans and a queued scroll at the same time.
*/
static void
recordDirty(Widget w, short startColumn, short startRow, short endColumn,
	short endRow)
{
    DtTermPrimitiveWidget tw = (DtTermPrimitiveWidget) w;
    struct termData *tpd = tw->term.tpd;
    short row;

    if (tpd->dirtyRowsAlloc < tw->term.rows) {
	tpd->dirtyStartCol = (short *) XtRealloc((char *) tpd->dirtyStartCol,
		tw->term.rows * sizeof(short));
	tpd->dirtyEndCol = (short *) XtRealloc((char *) tpd->dirtyEndCol,
		tw->term.rows * sizeof(short));
	for (row = tpd->dirtyRowsAlloc; row < tw->term.rows; row++) {
	    tpd->dirtyStartCol[row] = -1;
	    tpd->dirtyEndCol[row] = -1;
	}
	tpd->dirtyRowsAlloc = tw->term.rows;
    }

    for (row = startRow; row <= endRow; row++) {
	if (tpd->dirtyStartCol[row] < 0) {
	    tpd->dirtyStartCol[row] = startColumn;
	    tpd->dirtyEndCol[row] = endColumn;
	} else {
	    if (startColumn < tpd->dirtyStartCol[row])
		tpd->dirtyStartCol[row] = startColumn;
	    if (endColumn > tpd->dirtyEndCol[row])
		tpd->dirtyEndCol[row] = endColumn;
	}
    }
    tpd->dirtyRows = True;
}

/* paint (and forget) the dirty spans... */
void
_DtTermPrimRenderFlushDirty(Widget w)
{
    DtTermPrimitiveWidget tw = (DtTermPrimitiveWidget) w;
    struct termData *tpd = tw->term.tpd;
    Boolean saveDeferRender;
    short startColumn;
    short endColumn;
    short row;

    if (!tpd->dirtyRows) {
	return;
    }
    tpd->dirtyRows = False;

    saveDeferRender = tpd->deferRender;
    tpd->deferRender = False;
    for (row = 0; row < tpd->dirtyRowsAlloc; row++) {
	if (tpd->dirtyStartCol[row] < 0) {
	    continue;
	}
	startColumn = tpd->dirtyStartCol[row];
	endColumn = tpd->dirtyEndCol[row];
	tpd->dirtyStartCol[row] = -1;
	if (row < tw->term.rows) {
	    (void) _DtTermPrimRefreshText(w, startColumn, row, endColumn, row);
	}
    }
    tpd->deferRender = saveDeferRender;
    (void) _DtTermPrimNoteFramePainted(w);
}

/* a jump scroll is about to be queued: hand the dirty rows over to the
 * scrollRefreshRows flags, which will be scrolled with it...
 */
void
_DtTermPrimRenderDirtyToRefreshRows(Widget w)
{
    DtTermPrimitiveWidget tw = (DtTermPrimitiveWidget) w;
    struct termData *tpd = tw->term.tpd;
    short row;

    if (!tpd->dirtyRows) {
	return;
    }
    tpd->dirtyRows = False;

    for (row = 0; row < tpd->dirtyRowsAlloc; row++) {
	if (tpd->dirtyStartCol[row] >= 0) {
	    tpd->dirtyStartCol[row] = -1;
	    if (row < tw->term.rows) {
		tpd->scrollRefreshRows[row] = True;
	    }
	}
    }
}

/* forget the dirty spans (the whole window is going to be repainted, or
 * the widget is being destroyed)...
 */
void
_DtTermPrimRenderFreeDirty(Widget w)
{
    struct termData *tpd = ((DtTermPrimitiveWidget) w)->term.tpd;

    (void) XtFree((char *) tpd->dirtyStartCol);
    tpd->dirtyStartCol = (short *) 0;
    (void) XtFree((char *) tpd->dirtyEndCol);
    tpd->dirtyEndCol = (short *) 0;
    tpd->dirtyRowsAlloc = 0;
    tpd->dirtyRows = False;
}

void
_DtTermPrimRefreshText(Widget w, short startColumn, short startRow,
	short endColumn, short endRow)
{
    DtTermPrimitiveWidget tw = (DtTermPrimitiveWidget) w;
    struct termData *tpd = tw->term.tpd;
    TermBuffer tBuffer = tpd->termBuffer;
    int lineWidth;
    unsigned char *linePtr;
    short chunkStartColumn;
    short chunkWidth;
    enhValues enhancements;
    int lineNum;
    unsigned long valueMask;
    GC gc;
    XGCValues values;
    TermEnhInfoRec enhInfo;
    Boolean checkSelection = False;
    Pixel tmpPixel;
    XmTextPosition  begin, end;
    
    DebugF('t', 0, fprintf(stderr, ">>_DtTermPrimRefreshText() starting\n"));
    DebugF('t', 0, fprintf(stderr,
	    ">>_DtTermPrimRefreshText() startCol=%hd  startRow=%hd  endCol=%hd  endRow=%hd\n",
	    startColumn, startRow, endColumn, endRow));

    if (tpd->deferRender && tw->term.jumpScroll &&
	    !tpd->scroll.jump.scrolled) {
	/* just remember what needs to be painted (see recordDirty())... */
	if (startColumn < 0)
	    startColumn = 0;
	if (startRow < 0)
	    startRow = 0;
	if (endColumn >= tw->term.columns)
	    endColumn = tw->term.columns - 1;
	if (endRow >= tw->term.rows)
	    endRow = tw->term.rows - 1;
	if ((startColumn <= endColumn) && (startRow <= endRow)) {
	    (void) recordDirty(w, startColumn, startRow, endColumn, endRow);
	}
	return;
    }

    if (tpd->mbCurMax > 1)
    {
        _DtTermPrimRefreshTextWc(w, startColumn, startRow, endColumn, endRow);
        return;
    }

    /* clip start/end x/y... */
    if (startColumn <= 0)
	startColumn = 0;
    if (startRow <= 0)
	startRow = 0;
    if (endColumn >= tw->term.columns)
	endColumn = tw->term.columns - 1;
    if (endRow >= tw->term.rows)
	endRow = tw->term.rows - 1;

    /*
    ** don't display if we are in jump scroll and in the process
    ** of scrolling and inside the scroll region...
    */
    if (tw->term.jumpScroll && tpd->scroll.jump.scrolled) {
	/* set all the scrollRefreshRows flags... */
	for (; startRow <= endRow; startRow++) {
	    tpd->scrollRefreshRows[startRow] = True;
	}

	DebugF('t', 0,
		fprintf(stderr,
		">>_DtTermPrimRefreshText() jump scroll in progress, no render\n"));
        return;
    }

    if (!tpd->renderGC.gc) {
	/* get a drawImageString GC... */
	XGCValues values;

	/***********************************************************
	 * renderGC...
	 */
	/* set the GC fg and bg... */
	values.foreground = tw->term.reverseVideo ?
		tw->core.background_pixel : tw->primitive.foreground;
	values.background = tw->term.reverseVideo ?
		tw->primitive.foreground : tw->core.background_pixel;

	tpd->renderGC.gc = XCreateGC(XtDisplay(w), XtWindow(w),
		GCForeground | GCBackground, &values);

	/* set the GC cache values... */
	tpd->renderGC.foreground = values.foreground;
	tpd->renderGC.background = values.background;
	tpd->renderGC.fid = (Font) 0;

	/***********************************************************
	 * renderReverseGC...
	 */
	values.foreground = tw->term.reverseVideo ?
		tw->primitive.foreground : tw->core.background_pixel;
	values.background = tw->term.reverseVideo ?
		tw->core.background_pixel : tw->primitive.foreground;

	tpd->renderReverseGC.gc = XCreateGC(XtDisplay(w), XtWindow(w),
		GCForeground | GCBackground, &values);

	/* set the GC cache values... */
	tpd->renderReverseGC.foreground = values.foreground;
	tpd->renderReverseGC.background = values.background;
	tpd->renderReverseGC.fid = (Font) 0;

	/***********************************************************
	 * clearGC...
	 */
	values.foreground = tw->term.reverseVideo ?
		tw->primitive.foreground : tw->core.background_pixel;
	values.background = tw->term.reverseVideo ?
		tw->core.background_pixel : tw->primitive.foreground;

	tpd->clearGC.gc = XCreateGC(XtDisplay(w), XtWindow(w),
		GCForeground | GCBackground, &values);

	/* set the GC cache values... */
	tpd->clearGC.foreground = values.foreground;
	tpd->clearGC.background = values.background;
	tpd->clearGC.fid = (Font) 0;
    }

#ifdef SUN_MOTIF_PERF
    /* use the clear GC... */
    gc = tpd->clearGC.gc;

    valueMask = (unsigned long) 0;
    if (tpd->clearGC.foreground !=
	    tw->term.reverseVideo ?
	    tw->core.background_pixel : tw->primitive.foreground) {
        values.foreground =
	        tw->term.reverseVideo ?
	        tw->primitive.foreground :
	        tw->core.background_pixel;
        tpd->clearGC.foreground = values.foreground;
        valueMask |= GCForeground;
    }
    if (tpd->clearGC.background !=
	    tw->term.reverseVideo ?
	    tw->primitive.foreground :
	    tw->core.background_pixel) {
        values.background =
	        tw->term.reverseVideo ?
	        tw->core.background_pixel :
	        tw->primitive.foreground;
        tpd->clearGC.background = values.background;
        valueMask |= GCBackground;
    }
    if (valueMask) {
        (void) XChangeGC(XtDisplay(w), tpd->clearGC.gc,
	        valueMask, &values);
    }
    (void) XFillRectangle(XtDisplay(w),         /* Display		*/
		    XtWindow(w),		/* Drawable		*/
		    gc,				/* GC			*/
		    startColumn * tpd->cellWidth + tpd->offsetX,
						/* x			*/
		    startRow * tpd->cellHeight + tpd->offsetY,
						/* y			*/
		    (endColumn - startColumn + 1) * tpd->cellWidth,
						/* width		*/
		    (endRow - startRow + 1) * tpd->cellHeight);		
						/* height		*/
#endif /* SUN_MOTIF_PERF */

    for (; startRow <= endRow; startRow++) {
	/* if we are refreshing a full line, then we can clear the
	 * scrollRefreshRows flag for this line...
	 */
	if ((startColumn == 0) && (endColumn >= tw->term.columns - 1)) {
	    tpd->scrollRefreshRows[startRow] = False;
	}

	lineNum = startRow + tpd->topRow;
	if (!tw->term.jumpScroll && tpd->scroll.nojump.pendingScroll) {
            if (lineNum != tpd->scrollLockBottomRow)
            {
                lineNum -= tpd->scroll.nojump.pendingScrollLines;
            }
    	}

	/* are we in the selected area?... */
        if (tpd->useHistoryBuffer)
        {
            if (_DtTermPrimSelectGetSelection(w, &begin, &end) &&
                (begin < end) &&
                (lineNum >= (begin / (tpd->selectInfo->columns + 1)) - 
                            tpd->lastUsedHistoryRow) &&
                (lineNum <= (end   / (tpd->selectInfo->columns + 1)) - 
                            tpd->lastUsedHistoryRow)) {
                checkSelection = True;
            } else {
                checkSelection = False;
            }
        }
        else
        {
            if (_DtTermPrimSelectGetSelection(w, &begin, &end) &&
                (begin < end) &&
                (lineNum >= (begin / (tpd->selectInfo->columns + 1))) &&
                (lineNum <= (end   / (tpd->selectInfo->columns + 1))))  {
                checkSelection = True;
            } else {
                checkSelection = False;
            }
        }

	chunkStartColumn = startColumn;
	if (startColumn > endColumn) {
	    /* nothing to render on this line... */
	    continue;
	}

	if (lineNum >= tpd->lastUsedRow) {
	    /* we are pointing to empty screen space below the last used
	     * line of the display...
	     */
	    lineWidth = 0;
	    linePtr = NULL;
	} else if (lineNum < 0) {
	    if ((tpd->useHistoryBuffer) &&
		    (-lineNum <= tpd->lastUsedHistoryRow)) {
		/* get a line out of the history buffer... */
		lineWidth = MAX(0, MIN(endColumn - startColumn + 1,
		    _DtTermPrimBufferGetLineWidth(tpd->historyBuffer,
		    tpd->lastUsedHistoryRow + lineNum) - startColumn));
		linePtr =
		    _DtTermPrimBufferGetCharacterPointer(tpd->historyBuffer,
		    tpd->lastUsedHistoryRow + lineNum, startColumn);
	    } else {
		/* we are above the history buffer.  Should not happen, but...
		 */
		lineWidth = 0;
		linePtr = NULL;
	    }
	} else {
	    /* get the line width and a pointer to the data... */
	    lineWidth = MAX(0, MIN(endColumn - startColumn + 1,
		    _DtTermPrimBufferGetLineWidth(tBuffer, lineNum) -
		    startColumn));
	    linePtr = _DtTermPrimBufferGetCharacterPointer(tBuffer, lineNum,
		    startColumn);
	}

	while (lineWidth > 0) {
	    /* get the enhancement values for the first chunk of the
	     * string...
	     */
	    if (lineNum >= 0) {
		(void) _DtTermPrimBufferGetEnhancement(tBuffer,
						/* TermBuffer		*/
			lineNum,		/* row			*/
			chunkStartColumn,	/* col			*/
			&enhancements,		/* enhancements		*/
			&chunkWidth,		/* width        	*/
			countAll);		/* countWhich		*/
	    } else {
		/* get it from the history buffer... */
		(void) _DtTermPrimBufferGetEnhancement(tpd->historyBuffer,
						/* TermBuffer		*/
			tpd->lastUsedHistoryRow + lineNum,
						/* row			*/
			chunkStartColumn,	/* col			*/
			&enhancements,		/* enhancements		*/
			&chunkWidth,		/* width		*/
			countAll);		/* countWhich		*/
	    }

	    /* clip chunkWidth... */
	    if (chunkWidth > lineWidth)
		chunkWidth = lineWidth;

	    /* set reasonable defaults for our render info... */
	    enhInfo.fg = tw->primitive.foreground;
	    enhInfo.bg = tw->core.background_pixel;
	    enhInfo.font = tpd->defaultTermFont;
	    enhInfo.flags = (unsigned long) 0;

	    /* set our font and color from the enhancements... */
	    if (ENH_PROC(tBuffer)) {
                (void) (*(ENH_PROC(tBuffer)))(w, enhancements, &enhInfo);
	    }

	    /* if we are in reverse video mode... */
	    if (tw->term.reverseVideo) {
		/* flip fg and bg... */
		tmpPixel = enhInfo.fg;
		enhInfo.fg = enhInfo.bg;
		enhInfo.bg = tmpPixel;
	    }

	    /* are we in the selection area?... */
	    if (checkSelection && 
                _DtTermPrimSelectIsInSelection(w, lineNum, chunkStartColumn,
		                         chunkWidth, &chunkWidth)) {

		/* flip fg and bg... */
		tmpPixel = enhInfo.fg;
		enhInfo.fg = enhInfo.bg;
		enhInfo.bg = tmpPixel;
	    }
			
	    /* if secure, we will use a XFillRectangle, and we need
	     * foreground set to the background...
	     */

	    if (TermIS_SECURE(enhInfo.flags)) {
		/* render secure video locally...
		 */
		/* set the renderReverseGC... */
		valueMask = (unsigned long) 0;
		if (tpd->renderReverseGC.foreground != enhInfo.bg) {
		    tpd->renderReverseGC.foreground = enhInfo.bg;
		    values.foreground = enhInfo.bg;
		    valueMask |= GCForeground;
		}
		if (valueMask) {
		    (void) XChangeGC(XtDisplay(w), tpd->renderReverseGC.gc,
			    valueMask, &values);
		}
		(void) XFillRectangle(XtDisplay(w),
			XtWindow(w),
			tpd->renderReverseGC.gc,
			chunkStartColumn * tpd->cellWidth + tpd->offsetX,
			startRow * tpd->cellHeight + tpd->offsetY,
			tpd->cellWidth *  chunkWidth,
			tpd->cellHeight);

		/* underline as well... */
		if (TermIS_UNDERLINE(enhInfo.flags)) {
		    valueMask = (unsigned long) 0;
		    if (tpd->renderGC.foreground != enhInfo.fg) {
			tpd->renderGC.foreground = enhInfo.fg;
			values.foreground = enhInfo.fg;
			valueMask |= GCForeground;
		    }
		    if (valueMask) {
			(void) XChangeGC(XtDisplay(w), tpd->renderGC.gc,
				valueMask, &values);
		    }
		    (void) XDrawLine(XtDisplay(w),
						/* Display		*/
			    XtWindow(w),	/* Drawable		*/
			    tpd->renderGC.gc,	/* GC			*/
			    chunkStartColumn * tpd->cellWidth + tpd->offsetX,
						/* X1			*/
			    startRow * tpd->cellHeight + tpd->offsetY +
			    tpd->cellHeight - 1,
						/* Y1			*/
			    (chunkStartColumn + chunkWidth) * tpd->cellWidth +
			    tpd->offsetX - 1,	/* X2			*/
			    startRow * tpd->cellHeight + tpd->offsetY +
			    tpd->cellHeight - 1);
						/* Y2			*/
		}
	    } else if (!(tpd->xft && _DtTermPrimXftRender(w, enhInfo.font,
		    enhInfo.fg, enhInfo.bg, enhInfo.flags,
		    chunkStartColumn * tpd->cellWidth + tpd->offsetX,
		    startRow * tpd->cellHeight + tpd->offsetY,
		    linePtr, chunkWidth))) {
		(void) _DtTermPrimRenderText(
		    w,				/* Widget		*/
		    enhInfo.font,		/* TermFont		*/
		    enhInfo.fg,			/* fg Pixel		*/
		    enhInfo.bg,			/* bg Pixel		*/
		    enhInfo.flags,		/* flags		*/
		    chunkStartColumn * tpd->cellWidth + tpd->offsetX,
						/* x			*/
		    startRow * tpd->cellHeight + tpd->offsetY,
						/* y			*/
		    linePtr,			/* string		*/
		    chunkWidth);		/* width		*/
	    }
	    chunkStartColumn += chunkWidth;
	    lineWidth -= chunkWidth;
	    linePtr += chunkWidth;
	}

	/* clear any extra space in the line.  chunkStartColumn now points to
	 * the end of the line, and lineWidth == 0...
	 */
	while (endColumn - chunkStartColumn >= 0) {
	    chunkWidth = endColumn - chunkStartColumn + 1;
	    if (checkSelection && 
                _DtTermPrimSelectIsInSelection(w, lineNum, chunkStartColumn,
		                         chunkWidth, &chunkWidth)) {
		/* use the render gc set to the fg color... */
		gc = tpd->renderReverseGC.gc;

		valueMask = (unsigned long) 0;
		if (tpd->renderReverseGC.foreground !=
			tw->term.reverseVideo ?
			tw->core.background_pixel : tw->primitive.foreground) {
		    values.foreground =
			    tw->term.reverseVideo ?
			    tw->core.background_pixel :
			    tw->primitive.foreground;
		    tpd->renderReverseGC.foreground = values.foreground;
		    valueMask |= GCForeground;
		}
		if (valueMask) {
		    (void) XChangeGC(XtDisplay(w), tpd->renderReverseGC.gc,
			    valueMask, &values);
		}
#ifndef SUN_MOTIF_PERF
	    } else {
		/* use the clear GC... */
		gc = tpd->clearGC.gc;

		valueMask = (unsigned long) 0;
		if (tpd->clearGC.foreground !=
			tw->term.reverseVideo ?
			tw->core.background_pixel : tw->primitive.foreground) {
		    values.foreground =
			    tw->term.reverseVideo ?
			    tw->primitive.foreground :
			    tw->core.background_pixel;
		    tpd->clearGC.foreground = values.foreground;
		    valueMask |= GCForeground;
		}
		if (tpd->clearGC.background !=
			tw->term.reverseVideo ?
			tw->primitive.foreground :
			tw->core.background_pixel) {
		    values.background =
			    tw->term.reverseVideo ?
			    tw->core.background_pixel :
			    tw->primitive.foreground;
		    tpd->clearGC.background = values.background;
		    valueMask |= GCBackground;
		}
		if (valueMask) {
		    (void) XChangeGC(XtDisplay(w), tpd->clearGC.gc,
			    valueMask, &values);
		}
	    }
#endif /* not SUN_MOTIF_PERF */

	    if (isDebugFSet('t', 1)) {
#ifdef	BBA
#pragma BBA_IGNORE
#endif	/*BBA*/
		/* Fill in the clear area so we can see what is going to
		 * be displayed...
		 */
		(void) XFillRectangle(XtDisplay(w),
			XtWindow(w),
			tpd->renderGC.gc,
			chunkStartColumn * tpd->cellWidth + tpd->offsetX,
			startRow * tpd->cellHeight + tpd->offsetY,
			chunkWidth * tpd->cellWidth,
			tpd->cellHeight);
		(void) XSync(XtDisplay(w), False);
		(void) shortSleep(100000);
	    }
	    (void) XFillRectangle(XtDisplay(w),
						/* Display		*/
		    XtWindow(w),		/* Drawable		*/
		    gc,				/* GC			*/
		    chunkStartColumn * tpd->cellWidth + tpd->offsetX,
						/* x			*/
		    startRow * tpd->cellHeight + tpd->offsetY,
						/* y			*/
		    chunkWidth * tpd->cellWidth,
						/* width		*/
		    tpd->cellHeight);		/* height		*/
#ifdef SUN_MOTIF_PERF
	    }
#endif /* SUN_MOTIF_PERF */
	    chunkStartColumn += chunkWidth;
	}
    }
    DebugF('t', 0, fprintf(stderr, ">>_DtTermPrimRefreshText() finished\n"));
}


/**************************************************************************
 *  Function:
 *  	_DtTermPrimExposeText(): expose (refresh) the text in rectangular area
 *  
 *  Parameters:
 *  	Widget w: widget to expose
 *  	int x: starting x pixel in window
 *  	int y: starting y pixel in window
 *  	int width: width in pixels
 *  	int height: height in pixels
 *	Boolean isExposeEvent: true, deal with copyarea / expose overlap
 *  
 *  Returns:
 *  	<nothing>
 *  
 *  Notes:
 *  	This function will redisplay the text in a rectangular exposure
 *  	area.  The x, y, width, and height are in absolute pixels.  The
 *  	internal x and y offsets will be accounted for, and the minimum
 *  	number of characters will be displayed.  The algorithm has been
 *  	tuned (somewhat) and no longer exposes an extra character at the
 *  	end of the refresh lines and an extra line at the bottom of the
 *  	refresh area.  This can be verified by using the 't' and 'e'
 *  	debug flags.
 */

void
_DtTermPrimExposeText(Widget w, int x, int y, int width, int height,
	Boolean isExposeEvent)
{
    struct termData *tpd = ((DtTermPrimitiveWidget) w)->term.tpd;

    DebugF('e', 0, fprintf(stderr, ">>exposeText() starting\n"));
    DebugF('e', 0, fprintf(stderr,
	    ">>exposeText() startX=%d  startY=%d  width=%d  height=%d\n",
	    x, y, width, height));
    DebugF('e', 0, fprintf(stderr,
	    ">>             offsetX=%d  offsetY=%d  cellHeight=%d  cellWidth=%d\n",
	    tpd->offsetX, tpd->offsetY, tpd->cellHeight, tpd->cellWidth));

    /* The area is damaged where it is on the screen now.  If a jump
     * scroll is queued, the text there will be copied somewhere else
     * when the scroll is performed, and the scrollRefreshRows flags we
     * would set below are for the rows after the scroll.  So instead,
     * have the queued scroll repaint its whole region...
     */
    if (((DtTermPrimitiveWidget) w)->term.jumpScroll &&
	    tpd->scroll.jump.scrolled && (tpd->scroll.jump.scrollLines != 0)) {
	int regionRows = tpd->scrollBottomRow - tpd->scrollTopRow + 1;

	tpd->scroll.jump.scrollLines = (tpd->scroll.jump.scrollLines > 0) ?
		regionRows : -regionRows;
    }

    /* The following "hack" takes care of the problem of an exposure event
     * from the server and a copy area from the client crossing.  The
     * combination of these two events can cause a race condition which
     * manifests itself by leaving a hole in the terminal window.  What
     * happens is this:
     * 
     * A window is partially obscured.  The terminal emulator does a copy
     * area (scroll) which includes part of obscured area.  Before the
     * server processes the copy area, the window is unobscured, and the
     * server sends an exposure event back to the client.
     * 
     * - The window is partially obscured.
     * 
     * - The terminal emulator does a copy area (scroll) which includes a
     *   portion of the obscured area.  Normally, the server will generate
     *   a graphics exposure event for the obscured portion that it can't
     *   copy which will allow the terminal emulator to update the area.
     * 
     * - Before the server receives the copy area request, the server
     *   unobscures the window and sends an exposure event for the exposed
     *   area.  (This is where the hack comes into play and refreshes the
     *   scrolled portion of this area (and possibly some extra space as
     *   well)).
     * 
     * - The server processes the copy area.  Since the area in question is
     *   no longer obscured, the server will copy blank space and not
     *   generate a graphics exposure event.
     * 
     * - The terminal emulator processes the exposure event and refreshes
     *   the exposed area.  (This is the hack extends the exposure to cover
     *   the gap).
     * 
     * - You now have a blank chunk of the terminal window where the
     *   obscured area was scrolled (without the hack).
     * 
     * Our fix is similar to the one used in xterm.  The Motif text widget
     * uses a more brute force method and simply extends the exposure event
     * to the full height (or width) of the screen in the direction of the
     * copy area.
     */
    if (isExposeEvent && tpd->scrollInProgress) {
	int bothX1;
	int bothX2;
	int bothY1;
	int bothY2;

	bothX1 = MAX(tpd->scrollSrcX, x);
	bothY1 = MAX(tpd->scrollSrcY, y);
	bothX2 = MIN(tpd->scrollSrcX + tpd->scrollWidth, x + width - 1);
	bothY2 = MIN(tpd->scrollSrcY + tpd->scrollHeight, y + height - 1);

	if ((bothX2 > bothX1) && (bothY2 > bothY1)) {
	    (void) _DtTermPrimRefreshText(w,
		    (x - tpd->offsetX + tpd->scrollDestX - tpd->scrollSrcX) /
		    tpd->cellWidth,
		    (y - tpd->offsetY + tpd->scrollDestY - tpd->scrollSrcY) /
		    tpd->cellHeight,
		    (x + width - 1 - tpd->offsetX + tpd->scrollDestX -
		    tpd->scrollSrcX) / tpd->cellWidth,
		    (y + height - 1 - tpd->offsetY + tpd->scrollDestY -
		    tpd->scrollSrcY) / tpd->cellHeight);
	}
    }

    /* render the text... */
    DebugF('t', 0, fprintf(stderr, ">>exposeText() calling _DtTermPrimRefreshText()\n"));
    (void) _DtTermPrimRefreshText(w, (x - tpd->offsetX) / tpd->cellWidth,
	    (y - tpd->offsetY)  / tpd->cellHeight,
	    (x + width - 1 - tpd->offsetX) / tpd->cellWidth,
	    (y + height - 1 - tpd->offsetY) / tpd->cellHeight);

    DebugF('e', 0, fprintf(stderr, ">>exposeText() finished\n"));
}

void
_DtTermPrimFillScreenGap(Widget w)
{
    DtTermPrimitiveWidget tw = (DtTermPrimitiveWidget) w;    
    struct termData *tpd = tw->term.tpd;
    TermBuffer tBuffer = tpd->termBuffer;
    int linesNeeded;
    int linesCopied;
    int historyLinesNeeded;
    int i1;
    TermLineSelection selectionFlag;

    /* before we insert any text, we need to insure that the cursor is
     * on a valid buffer row.  If not, we will need to fill in any gap
     * between the lastUsedRow and the current cursor postion with 0
     * width lines, and get a buffer row for the current cursor row...
     */
    if (tpd->topRow + tpd->cursorRow >= tpd->lastUsedRow) {
	/* if there are lines left in the buffer, just use them...
	 */
	/* this does not effect the position of the selection... */
	for (; (tpd->lastUsedRow < tpd->bufferRows) &&
		(tpd->topRow + tpd->cursorRow >= tpd->lastUsedRow); ) {
	    /* all we need to do is clear the line... */
	    _DtTermPrimBufferClearLine(tBuffer, tpd->lastUsedRow++, 0);
	}

	/* if we still need more lines, then we will need to steal from
	 * the top of the buffer...
	 */
	if (tpd->topRow + tpd->cursorRow >= tpd->lastUsedRow) {
	    if (tpd->memoryLockMode == SCROLL_LOCKprotect) {
		if (!tpd->warningDialogMapped) {
		    (void) _DtTermPrimWarningDialog(w,
			    GETMESSAGE(NL_SETN_PrimRend, 1,"MEMORY FULL\nPress OK to clear"));
		}
	    } else {
		/* figure out how many lines are needed... */
		linesNeeded = tpd->topRow + tpd->cursorRow -
			(tpd->lastUsedRow - 1);
		linesCopied = 0;
		/* before we drop them off of the top, if we are
		 * using a history buffer, we need to transfer them 
		 * into the history buffer...
		 */
		if (tpd->useHistoryBuffer &&
			(tpd->scrollLockTopRow == 0) &&
			(tpd->scrollLockBottomRow >= (tw->term.rows - 1))) {
		    /* do we have enough lines in the history buffer, or
		     * do we need to steal some from the top?...
		     */
		    historyLinesNeeded = linesNeeded -
			    (tpd->historyBufferRows - tpd->lastUsedHistoryRow);
		    if ((historyLinesNeeded > 0) &&
			    (tpd->historyBufferRows > 0)) {
			/* take them from the top...  */
			/* we are effectively deleting the lines from the
			 * top of the combined buffers...
			 */
			(void) _DtTermPrimSelectDeleteLines(w, 0,
				historyLinesNeeded);
			/* move the lines from the top to the bottom... */
			(void) _DtTermPrimBufferInsertLineFromTB(
				tpd->historyBuffer, tpd->historyBufferRows - 1,
				historyLinesNeeded, insertFromTop);
			/* the lines are now freed, adjust the used count... */
			tpd->lastUsedHistoryRow -= historyLinesNeeded;
			if (tpd->lastUsedHistoryRow < 0) {
			    tpd->lastUsedHistoryRow = 0;
			}
		    }

		    /* copy the lines over... */
		    for (i1 = 0; (i1 < linesNeeded) &&
			    (tpd->lastUsedHistoryRow < tpd->historyBufferRows);
			    i1++) {
			termChar *c1;
			short length;
			termChar *overflowChars;
			short overflowCount;

			/* the cheap way: give the line itself to the history
			 * buffer, and the active buffer the unused history
			 * line, which is cleared when it is moved to the
			 * bottom below (its selection flag has to be clear
			 * before that, or we would release the selection)...
			 */
			if (_DtTermPrimBufferSwapLines(tpd->historyBuffer,
				tpd->lastUsedHistoryRow, tBuffer, i1)) {
			    (void) _DtTermPrimBufferSetInSelectionFlag(
				tBuffer, i1, (TermLineSelection) 0);
			    (void) tpd->lastUsedHistoryRow++;
			    (void) linesCopied++;
			    continue;
			}

			/* get the line from the active buffer... */
			length = _DtTermPrimBufferGetLineLength(tBuffer,
				i1);

			/*
			** stuff it into the history buffer...
			** (but only if there is something to copy)
			*/
			if (length > 0) {
			    unsigned char eIndex;
			    short eCol;
			    short eCount;
			    enhValue *eValues = (enhValue *)NULL;

			    overflowChars = (termChar *) XtMalloc(BUFSIZ * sizeof (termChar));
			    /* Perpetuate the enhancements. */
			    for (eCol = 0; eCol < length; eCol += eCount)
			    {
				if (_DtTermPrimBufferGetEnhancement(tBuffer,
					i1, eCol, &eValues,
					&eCount, countAll))
				{
				    if ((eValues == (enhValue *)NULL) ||
					(eCount <= 0))
					break;

				    for (eIndex = 0;
					 eIndex < NUM_ENH_FIELDS(tBuffer);
					 eIndex++)
				    {
					_DtTermPrimBufferSetEnhancement(
					    tpd->historyBuffer,
					    tpd->lastUsedHistoryRow,
					    eCol, eIndex, eValues[eIndex]);
				    }

				    c1 = _DtTermPrimBufferGetCharacterPointer(
					    tBuffer, i1, eCol);

				    (void) _DtTermPrimBufferInsert(
					    tpd->historyBuffer,
					    tpd->lastUsedHistoryRow,
					    eCol, c1, eCount,
					    False, &overflowChars,
					    &overflowCount);
				}
				else break;
			    }

			    if (eCol < length)
			    {
				/* Clear out enhancement values if necessary */
				if (eValues != (enhValue *)NULL)
				{
				    for (eIndex = 0;
					 eIndex < NUM_ENH_FIELDS(tBuffer);
					 eIndex++)
				    {
					_DtTermPrimBufferSetEnhancement(
					    tpd->historyBuffer,
					    tpd->lastUsedHistoryRow,
					    eCol, eIndex, 0);
				    }
				}

				c1 = _DtTermPrimBufferGetCharacterPointer(
					tBuffer, i1, eCol);

				(void) _DtTermPrimBufferInsert(
					tpd->historyBuffer,
					tpd->lastUsedHistoryRow,
					eCol, c1,
					length - eCol,
					False, &overflowChars,
					&overflowCount);
			    }

			    (void) XtFree((char *) overflowChars); 
			} else {
			    (void) _DtTermPrimBufferClearLine(
				    tpd->historyBuffer,
				    tpd->lastUsedHistoryRow, 0);
			}
			/* perpetuate the state of the wrap flag... */
			(void) _DtTermPrimBufferSetLineWrapFlag(
			    tpd->historyBuffer,
			    tpd->lastUsedHistoryRow,
			    _DtTermPrimBufferTestLineWrapFlag(tBuffer, i1));
			/* perpetuate the state of the inSelection flag...
			 */

			selectionFlag =
				_DtTermPrimBufferGetInSelectionFlag(
					tBuffer, i1);
			(void) _DtTermPrimBufferSetInSelectionFlag(
				tpd->historyBuffer,
				tpd->lastUsedHistoryRow,
				selectionFlag);
		
			/* clear the inselection flag before we scroll
			 * the lines off or we will end up releasing the
			 * selection...
			 */
			(void) _DtTermPrimBufferSetInSelectionFlag(
			    tBuffer, i1, (TermLineSelection) 0);
			(void) tpd->lastUsedHistoryRow++;
			(void) linesCopied++;
		    }
		}
		    
		/* take them from the top.  If we are about to take lines
		 * from the top without first copying them into the
		 * history buffer, we need to adjust the selection
		 * position...
		 */
		if (linesNeeded > linesCopied) {
		    (void) _DtTermPrimSelectDeleteLines(w,
			    tpd->lastUsedHistoryRow + linesCopied,
			    linesNeeded - linesCopied);
		}
		(void) _DtTermPrimBufferInsertLineFromTB(tBuffer,
			tpd->bufferRows - 1,
			linesNeeded, insertFromTop);
		/* adjust everything... */
		tpd->topRow -= linesNeeded;
	    }
	}
    }
}

/*
** The overflow buffer for buffer inserts.  An insert of n characters
** can push out at most n plus a line's worth of characters, and the
** insert-with-wrap path inserts those into the next line, which can
** push out another line's worth.  Size for wchar_t so that both the
** single byte and the wide character inserts can use it.
*/
termChar *
_DtTermPrimRenderGetOverflowBuffer(Widget w, int numChars)
{
    DtTermPrimitiveWidget tw = (DtTermPrimitiveWidget) w;
    struct termData *tpd = tw->term.tpd;
    int needed;

    needed = numChars + 2 * _DtTermPrimBufferGetCols(tpd->termBuffer) + 2;
    if (needed < BUFSIZ)
	needed = BUFSIZ;
    needed *= sizeof(wchar_t);

    if (tpd->overflowBufferLen < needed) {
	tpd->overflowBuffer = (termChar *)
		XtRealloc((char *) tpd->overflowBuffer, needed);
	tpd->overflowBufferLen = needed;
    }
    return(tpd->overflowBuffer);
}

int
_DtTermPrimInsertText(Widget w, unsigned char *buffer, int length)
{
    DtTermPrimitiveWidget tw = (DtTermPrimitiveWidget) w;
    struct termData *tpd = tw->term.tpd;
    wchar_t *wcBuffer;
    int *byteOffsets;
    int wcBufferLen = 0;
    int pos = 0;
    int inserted;
    Boolean shared = !tpd->wcBufferInUse;

    if (length <= 0)
	return 0;

    /* Keep the original byte offset of every scalar so that a short
     * insert can return a byte count. Use private scratch on reentry.
     */
    if (shared) {
	if (tpd->wcBufferLen < length) {
	    tpd->wcBufferLen = MAX(length, BUFSIZ);
	    tpd->wcBuffer = (wchar_t *) XtRealloc((char *) tpd->wcBuffer,
		    tpd->wcBufferLen * sizeof(wchar_t));
	    tpd->wcByteOffsets = (int *) XtRealloc((char *) tpd->wcByteOffsets,
		    tpd->wcBufferLen * sizeof(int));
	}
	wcBuffer = tpd->wcBuffer;
	byteOffsets = tpd->wcByteOffsets;
	tpd->wcBufferInUse = True;
    } else {
	wcBuffer = (wchar_t *) XtMalloc(length * sizeof(wchar_t));
	byteOffsets = (int *) XtMalloc(length * sizeof(int));
    }

    while (pos < length) {
	uint32_t scalar;
	int charLen = _DtTermUtf8Decode(buffer + pos, length - pos, &scalar);

	if (charLen <= 0) {
	    /* ParseInput holds any genuine trailing prefix. A text run can
	     * end just before a control byte that made the prefix invalid.
	     */
	    scalar = DTTERM_UTF8_REPLACEMENT;
	    charLen = 1;
	}
	byteOffsets[wcBufferLen] = pos;
	wcBuffer[wcBufferLen++] = (wchar_t) scalar;
	pos += charLen;
    }

    inserted = _DtTermPrimInsertTextWc(w, wcBuffer, wcBufferLen);
    pos = (inserted < wcBufferLen) ? byteOffsets[inserted] : length;

    if (shared) {
	tpd->wcBufferInUse = False;
    } else {
	XtFree((char *) wcBuffer);
	XtFree((char *) byteOffsets);
    }
    return pos;
}

Boolean
_DtTermPrimParseInput
(
    Widget		  w,
    unsigned char	 *buffer,
    int			  len,
    unsigned char	**dangleBuffer,
    int			 *dangleBufferLen
)
{
    DtTermPrimitiveWidget tw = (DtTermPrimitiveWidget) w;
    struct termData *tpd = tw->term.tpd;
    DtTermPrimitiveClassPart *termClassPart = &(((DtTermPrimitiveClassRec *)
	    (tw->core.widget_class))->term_primitive_class);
    int i;
    int insertStart = 0;
    Boolean partial = False;
    Boolean turnCursorOn = False;
    unsigned char *tmpBuffer = NULL;

    *dangleBuffer = NULL;
    *dangleBufferLen = 0;

    /* A valid prefix from the previous read precedes any new input. */
    if (tpd->mbPartialCharLen > 0) {
	tmpBuffer = (unsigned char *) XtMalloc(len + tpd->mbPartialCharLen);
	(void) memcpy(tmpBuffer, tpd->mbPartialChar, tpd->mbPartialCharLen);
	if (len > 0)
	    (void) memcpy(tmpBuffer + tpd->mbPartialCharLen, buffer, len);
	buffer = tmpBuffer;
	len += tpd->mbPartialCharLen;
	tpd->mbPartialCharLen = 0;
    }

    if (CURSORoff != tpd->cursorState) {
	(void) _DtTermPrimCursorOff(w);
	turnCursorOn = True;
    }

    for (i = 0; i < len && tpd->ptyInputId; ) {
	int charLen;

	/* The common case is a run of ASCII text in the start state.
	 * Preserve the existing treatment of DEL as text in this state.
	 */
	if (!tpd->parserNotInStartState && buffer[i] >= 0x20 &&
		buffer[i] < 0x80) {
	    do {
		i++;
	    } while (i < len && buffer[i] >= 0x20 && buffer[i] < 0x80);
	    continue;
	}

	charLen = _DtTermUtf8Decode(buffer + i, len - i, NULL);
	if (charLen == 0) {
	    partial = True;
	    break;
	}
	if (charLen < 0)
	    charLen = 1;  /* consume one original byte per replacement */

	/* Only ASCII controls go to the parser from the start state.
	 * A high byte can never be an 8-bit control, even if malformed.
	 */
	if (buffer[i] < 0x20 || tpd->parserNotInStartState) {
	    if (i > insertStart) {
		insertStart += (*termClassPart->term_insert_proc)(w,
			buffer + insertStart, i - insertStart);
		if (insertStart != i || !tpd->ptyInputId)
		    goto save_remainder;
	    }
	    tpd->parserNotInStartState = _DtTermPrimParse(w, buffer + i, charLen);
	    insertStart = i + charLen;
	}
	i += charLen;
    }

    if (i > insertStart) {
	insertStart += (*termClassPart->term_insert_proc)(w,
		buffer + insertStart, i - insertStart);
    }
    if (partial && insertStart == i) {
	/* If insertion stopped early, leave the prefix in the dangle
	 * buffer with the earlier bytes, in their original stream order.
	 */
	(void) memcpy(tpd->mbPartialChar, buffer + i, len - i);
	tpd->mbPartialCharLen = len - i;
	insertStart = len;
    }

save_remainder:
    if (insertStart < len) {
	*dangleBufferLen = len - insertStart;
	*dangleBuffer = (unsigned char *) XtMalloc(*dangleBufferLen);
	(void) memcpy(*dangleBuffer, buffer + insertStart, *dangleBufferLen);
    }
    if (turnCursorOn)
	(void) _DtTermPrimCursorOn(w);
    if (tmpBuffer)
	XtFree((char *) tmpBuffer);
    return *dangleBuffer == NULL;
}

/* 
** Pad the current line from the current end of line up to (and
** including) the current cursor column.
*/
void
_DtTermPrimRenderPadLine
(
    Widget          w
)
{
    DtTermPrimitiveWidget          tw = (DtTermPrimitiveWidget) w;    
    struct termData    *tpd = tw->term.tpd;
    TermBuffer          tBuffer = tpd->termBuffer;
    short               currentWidth;

    /* before we pad this line, we need to insure that cursor is on a
     * valid buffer row...
     */
    (void) _DtTermPrimFillScreenGap(w);

    currentWidth = _DtTermPrimBufferGetLineWidth(tBuffer,
	    tpd->topRow + tpd->cursorRow);
    if (tpd->cursorColumn >= currentWidth) {
	_DtTermPrimBufferPadLineWc(tBuffer, tpd->topRow + tpd->cursorRow,
		tpd->cursorColumn + 1);
	_DtTermPrimRefreshText(w, currentWidth, tpd->cursorRow, tpd->cursorColumn,
		tpd->cursorRow);
    }
}

void
_DtTermPrimDestroyFont(
    Widget		  w,
    TermFont		  font
)
{
    if (font) (void) (*(font->destroyFunction))(w, font);
    return;
}

void
_DtTermPrimRenderText(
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
    (void) (*(font->renderFunction))(w, font, fg, bg, flags, x, y, string, len);
    return;
}
