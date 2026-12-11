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
 * (c) Copyright 1995, 1996 Digital Equipment Corporation.		*
 * (c) Copyright 1996 FUJITSU LIMITED.					*
 * (c) Copyright 1996 Hitachi.						*
 */

#include "TermHeader.h"
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <Xm/Xm.h>
#include <Xm/AtomMgr.h>
#include <Xm/CutPaste.h>
#include <Xm/XmPrivate.h>
#include <Xm/ScrollBarP.h>
#include "TermPrimAction.h"
#include "TermPrimDebug.h"
#include "TermPrimP.h"
#include "TermPrimData.h"
#include "TermPrimRender.h"
#include "TermPrimSelectP.h"
#include "TermPrimBufferP.h"
#include "TermPrimUtf8.h"
#include <Xm/DropSMgr.h>
#include <Xm/DropTrans.h>
#include <limits.h>
#include <wctype.h>

/* This is for Sun's two button mouse */

static char _DtTermEventBindingsCDE[] = "\
~c ~s ~m ~a <Btn1Down>:process-press(grab-focus,process-bdrag)\n\
~c s ~m ~a <Btn1Down>:process-press(extend-start,process-bdrag)\n\
~c ~m ~a <Btn1Motion>:select-adjust()\n\
~c ~m ~a <Btn1Up>:extend-end()";
static char _DtTermEventBindingsCDEBtn2[] = "\
<Btn2Down>:extend-start()\n\
<Btn2Motion>:select-adjust()\n\
<Btn2Up>:extend-end()";

static
XmTextScanType defaultScanArray[] =
{
    XmSELECT_POSITION,
    XmSELECT_WORD,
    XmSELECT_LINE,
    XmSELECT_ALL
};

static void RegisterDropSite( Widget w );
static void doExtendedSelection (Widget  w,Time  eventTime);

/*
** A timestamp to disown the primary selection with.  We used to get the
** current server time, which is a blocking round trip (a zero length
** property change, waiting for its PropertyNotify).  The time of the
** last event we processed will do: it is no later than the server's
** current time, and no earlier than the time we acquired the selection
** with (which came from an event, or was this time when we took it),
** which is what Xt and the server check.  If somebody else has taken
** the selection since (at a later time), the server now leaves their
** selection alone, rather than clearing it...
*/
static Time
disownTime
(
     Widget w,
     TermSelectInfo selectInfo
)
{
    Time time = XtLastTimestampProcessed(XtDisplay(w));

    /* (server times wrap around after 49 days; compare the difference) */
    if ((time == CurrentTime) ||
	    ((long) (time - selectInfo->primaryTime) < 0)) {
	time = selectInfo->primaryTime;
    }
    return(time);
}


static void
setScanType
(
    Widget  w,
    XEvent *event
)
{
    TermSelectInfo  selectInfo = 
                    ((DtTermPrimitiveWidget)w)->term.tpd->selectInfo;
    int             multiClickTime;
    int             i;

    multiClickTime = XtGetMultiClickTime(XtDisplay(w));

    if (event->xbutton.time > selectInfo->lastTime &&
        event->xbutton.time - selectInfo->lastTime <
			 (multiClickTime == 200 ? 500 : multiClickTime))
    {
        i = 0;
	while (i < selectInfo->scanArraySize && 
               selectInfo->scanArray[i] != selectInfo->scanType)
        {
            i++;
        }

	if (++i >= selectInfo->scanArraySize)
        {
            i = 0;
        }
	selectInfo->scanType = selectInfo->scanArray[i];
    } 
    else
    {	
        /* single-click event */
        selectInfo->scanType = selectInfo->scanArray[0];
    }
    
    selectInfo->lastTime = event->xbutton.time;
}

/* 
** convert a row,col pair into the equivalent XmTextPosition
** 
** NOTE: 
**     this routine assumes that the calling routine as already checked
**     row and col to insure that they are within the bounds of the terminal
**     buffer (see _DtTermPrimSelectGrabFocus)
*/
XmTextPosition
rowColToPos
(
    DtTermPrimitiveWidget   tw,
    int                   row,
    short                   col
)
{
    DtTermPrimData  tpd = tw->term.tpd;

    return(((tpd->selectInfo->columns + 1) * 
            (row + tpd->lastUsedHistoryRow)) + col);
}

/* 
** getSelection
*/
Boolean
_DtTermPrimSelectGetSelection
(
    Widget          w,
    XmTextPosition *begin,
    XmTextPosition *end
)
{
    TermSelectInfo  selectInfo = 
                    ((DtTermPrimitiveWidget)w)->term.tpd->selectInfo;

    if (selectInfo->ownPrimary && 
        (selectInfo->begin <= selectInfo->end) &&
        selectInfo->begin >= 0)
    {
        *begin = selectInfo->begin;
        *end   = selectInfo->end;
        return(True);
    }
    else
    {
        *begin = 0;
        *end   = 0;
        selectInfo->ownPrimary = False;
        return(False);
    }
}    


/* 
** convert an x,y pair into the appropriate text position
** 
** Since positions count the number of inter-character spaces, there is
** one more x position on a line than columns on a line; xPos can be in
** the range (0, selectInfo->columns + 1).  The same is true for yPos,
** it can be in the range (0, tpd->lastUsedRow - tpd->topRow - 1)
**
** In the case that we have a history buffer to deal with, text positions
** in the history buffer are forced to come before positions in the term
** buffer.
**
** NOTE: 
**     this routine assumes that the calling routine as already checked
**     x and y to insure that they are within the bounds of the terminal
**     window (see _DtTermPrimSelectGrabFocus)
** NOTE: 
**     I believe I'm now doing all checking in this routine for confining
**     the x,y to the window.  Disregard the previous note. TMH
*/
static 
XmTextPosition
xyToPos
(
    DtTermPrimitiveWidget   tw,
    int                     x,                /* pixel */
    int                     y                 /* pixel */
)
{
    DtTermPrimData  tpd        = tw->term.tpd;
    TermSelectInfo  selectInfo = tpd->selectInfo;
    TermBuffer      tb;
    int           row;
    int           yPos;
    short           xPos;
    static int    oldYPos = -1;
    static short    oldXPos = -1;
    

    if ( x<0) x = 0;  
    if ( x > (int) tw->core.width) x = tw->core.width;  
    /* 
    ** convert pixel units to character positions
    */
    yPos = (MAX(0, y) - tpd->offsetY) / tpd->cellHeight;
    
    /* 
    ** yPos cannot exceed the buffer or screen
    */
    yPos = MIN(yPos, MIN(tw->term.rows, tpd->lastUsedRow - tpd->topRow) - 1) +
           tpd->topRow;

    /* 
    ** consider the possibility that we have a history buffer
    */
    if (tpd->useHistoryBuffer)
    {
        if (yPos < 0)
        {
            /* 
            ** yPos is not in the history buffer (order is important,
            ** step 2 must come before step 3):
            **    1) point to history buffer
            **    2) adjust yPos
            **    3) decide which row of the buffer we are concerned
            **       with
            */
            tb  = tpd->historyBuffer;
            yPos += tpd->lastUsedHistoryRow;
            row = yPos;
        }
        else
        {
            /* 
            ** yPos is not in the history buffer (order is important,
            ** step 2 must come before step 3):
            **    1) point to term buffer
            **    2) decide which row of the buffer we are concerned
            **       with
            **    3) adjust yPos
            */
            tb  = tpd->termBuffer;        
            row = yPos;    
            yPos += tpd->lastUsedHistoryRow;            
        }
    }
    else
    {
        tb   = tpd->termBuffer;        
        row  = yPos; 
    }

    xPos = (((x - tpd->offsetX) + (tpd->cellWidth / 2)) / tpd->cellWidth) ;

    /* Move a position that splits a wide character to one of its edges. */
    if (xPos > 0) {
        TermCharInfoRec ch;

        if (_DtTermPrimGetCharacterInfo(tb, row, xPos, &ch) &&
                ch.width == 2 && ch.startCol != xPos) {
            if (xPos * tpd->cellWidth < x - tpd->offsetX)
                xPos++;
            else
                xPos--;
        }
    }
    
        
    if ((yPos != oldYPos) || (xPos != oldXPos))
    {
        oldYPos = yPos;
        oldXPos = xPos;
    }
    return (((selectInfo->columns + 1) * yPos) + xPos);
}

/*
 * Takes a linear position and return buffer, row, and col.
 * Since positions are between characters, this returns the col to
 * right of the position.
 */
static void
posToBufferRowCol
(
    DtTermPrimitiveWidget  tw,
    XmTextPosition pos,
    TermBuffer *pb,
    int *row,
    short *col
)
{
    DtTermPrimData   tpd        = tw->term.tpd;
    TermSelectInfo   selectInfo = tpd->selectInfo;
    int lrow;
    short lcol;

    lrow = pos / (selectInfo->columns + 1);
    lcol = pos - (lrow * (selectInfo->columns + 1));

    if ( tpd->useHistoryBuffer ) lrow -= tpd->lastUsedHistoryRow ;  

    if ( lrow < 0 )  {   /* in history buffer */
       *pb=tw->term.tpd->historyBuffer ;
       lrow += tpd->lastUsedHistoryRow ; 
     }
    else
     {
       *pb = tpd->termBuffer ;
     }
    *row = lrow ;
    *col = lcol ;
}

/*
 * Takes a buffer, row and column and returns the linear position.
 */
static XmTextPosition
bufferRowColToPos
(
    DtTermPrimitiveWidget  tw,
    TermBuffer pb,
    int row,
    short col
)
{
    DtTermPrimData   tpd        = tw->term.tpd;
    XmTextPosition pos;

    /* assume row, col in the history buffer or there is no history */
    pos = (tpd->selectInfo->columns + 1) * row + col;

    if ( tpd->useHistoryBuffer && pb == tpd->termBuffer)   
      pos += (tpd->selectInfo->columns + 1) * (tpd->lastUsedHistoryRow) ;
    return(pos) ;
}
   

static XmTextPosition
scan
(
    DtTermPrimitiveWidget   tw,
    XmTextPosition          scanStart, 
    XmTextScanType          scanType,
    TermScanDirection       scanDir,
    int                     count,
    Boolean                 inclusive
)
{
    DtTermPrimData   tpd        = tw->term.tpd;
    TermSelectInfo   selectInfo = tpd->selectInfo;
    XmTextPosition   position   = scanStart;
    int            row;
    short            col;
    TermBuffer pb ;
    

    switch(scanType)
    {
      case XmSELECT_POSITION:
        posToBufferRowCol(tw, position, &pb, &row, &col) ;
        if ( col  > _DtTermPrimBufferGetLineWidth(pb, row) )
         {
            col  = selectInfo->columns + 1;
            position = bufferRowColToPos(tw,pb,row,col) ;
         }
        break;
      case XmSELECT_WORD:
       {
        TermCharInfoRec ch;
        short width;

        posToBufferRowCol(tw, position, &pb, &row, &col);
        width = _DtTermPrimBufferGetLineWidth(pb, row);
        if (col > width)
            break;

        if (!_DtTermPrimGetCharacterInfo(pb, row, col, &ch))
            break;
        col = ch.startCol;
        switch (scanDir) {
        case scanLeft:
            if (col > 0)
                --col;
            _DtTermPrimGetCharacterInfo(pb, row, col, &ch);
            while (ch.u.pwc && !iswspace(*ch.u.pwc)) {
                col = ch.startCol - 1;
                if (col < 0)
                    break;
                _DtTermPrimGetCharacterInfo(pb, row, col, &ch);
            }
            ++col;
            break;
        case scanRight:
            while (col < width && ch.u.pwc && !iswspace(*ch.u.pwc))
                _DtTermPrimGetCharacterInfo(pb, row, ++col, &ch);
            break;
        }
        position = bufferRowColToPos(tw, pb, row, col);
       }
        break;
      case XmSELECT_LINE:
       {
        
        posToBufferRowCol(tw, position, &pb, &row, &col) ;
        col = 0;
        switch(scanDir)
        {
          case scanLeft:
            break;
          case scanRight:
            col =  selectInfo->columns + 1;
            break;
        }
        position = bufferRowColToPos(tw,pb,row,col) ;
       }
       break;
      case XmSELECT_ALL:
        switch(scanDir)
        {
          case scanLeft:
            position = 0;
            break;
          case scanRight:
            pb  = tpd->termBuffer ;
            row = tpd->lastUsedRow-1;
            col = _DtTermPrimBufferGetLineWidth(pb,row) ;
            position = bufferRowColToPos(tw,pb,row,col) ;
            break;
        }
        break;
      default:
        break;
    }
    return(position);
}

/* 
** refresh all text from start up to stop
** 
** NOTE: 
**     We assume that start is always <= than stop
*/
void
_DtTermPrimRenderRefreshTextLinear
(
    Widget          w,
    XmTextPosition  start,
    XmTextPosition  stop
)
{
    DtTermPrimitiveWidget   tw         = (DtTermPrimitiveWidget) w;
    DtTermPrimData          tpd        = tw->term.tpd;
    TermSelectInfo          selectInfo = tpd->selectInfo;
    int                     startRow;
    short                   startCol;
    int                     stopRow;
    short                   stopCol;
    

    /* 
    ** Turn XmTextPosition into a row and column
    */
    startRow = start / (selectInfo->columns + 1);
    startCol = start - (startRow * (selectInfo->columns + 1));
    stopRow  = stop / (selectInfo->columns + 1);
    stopCol  = stop - (stopRow * (selectInfo->columns + 1));
    
    /* 
    ** Accomodate the history buffer as necessary
    */
    if (tpd->useHistoryBuffer)
    {
        startRow -= tpd->lastUsedHistoryRow;
        stopRow  -= tpd->lastUsedHistoryRow;
    }

    /* 
    ** Now adjust for the top of the window
    */
    startRow -= tpd->topRow;
    stopRow  -= tpd->topRow;
    

    /*
    ** (_DtTermPrimRefreshText() takes short window rows and ignores
    ** those outside the window, so rows far outside of it, which are
    ** possible with a long history, are passed as -1 or rows)...
    */
#define	WINDOW_ROW(r)	((short) MAX(-1, MIN((r), tw->term.rows)))

    /*
    ** refresh the first (and possibly only) line
    */
    if (startRow == stopRow)
    {
        _DtTermPrimRefreshText((Widget)tw, startCol, WINDOW_ROW(startRow), 
                               stopCol, WINDOW_ROW(startRow));
        return;
    }
    _DtTermPrimRefreshText((Widget)tw, startCol, WINDOW_ROW(startRow), 
                      selectInfo->columns - 1, WINDOW_ROW(startRow));
    
    /* 
    ** refresh the middle block (if there is one)
    */
    if (startRow++ < stopRow)
    {
        _DtTermPrimRefreshText((Widget)tw, 0, WINDOW_ROW(startRow), 
                         selectInfo->columns - 1, WINDOW_ROW(stopRow - 1));
    }

    /* 
    ** refresh the last line 
    */
    _DtTermPrimRefreshText((Widget)tw, 0, WINDOW_ROW(stopRow), stopCol,
			   WINDOW_ROW(stopRow));
#undef	WINDOW_ROW
    
}


static void
setSelection
(
    DtTermPrimitiveWidget   tw,
    XmTextPosition          begin, 
    XmTextPosition          end,
    Time                    selectTime,
    Boolean                 fromLoseSelection
)
{
    TermSelectInfo  selectInfo = tw->term.tpd->selectInfo;
    XmTextPosition  oldBegin, oldEnd;
    Boolean         disJoint;       /* true if new and current are disjoint */
    int	    selectLineBegin;
    short	    selectColBegin;
    int	    selectLineEnd;
    short	    selectColEnd;

    Debug('c', fprintf(stderr, ">>setSelection() starting\n"));

    if (selectInfo->ownPrimary == False &&
        begin > end)
    {
        Debug('c', fprintf(stderr, ">>setSelection() finishing a\n"));
        return;
    }    

    if (begin < 0)
    {
        begin = 0;
        end   = 0;
    }
    
    if (selectInfo->ownPrimary)
    {
        /* 
        ** we own the selection see how much (if any) of the selected
        ** area needs to be unhighlighted...
        */
        if (selectInfo->begin < selectInfo->end)
        {
            /* 
            ** We own the selection, and its highlighted...
            */
            if ((end <= selectInfo->begin) ||
                (begin >= selectInfo->end))
            {
                /* 
                ** The two areas don't intersect, simply clear the old
                ** area...
                */
                Debug('c', fprintf(stderr, "    new & old are disjoint\n"));
                selectInfo->ownPrimary = False;
                _DtTermPrimRenderRefreshTextLinear((Widget)tw, 
                                                   selectInfo->begin,
                                                   selectInfo->end - 1);
                selectInfo->ownPrimary = True;
                disJoint = True;
            }
            else
            {
                /* 
                ** There is some intersection, save the current begin
                ** and end so we can clean things up later.
                */
                Debug('c', fprintf(stderr, "    new & old intersect\n"));
                oldBegin = selectInfo->begin;
                oldEnd   = selectInfo->end;
                disJoint = False;
            }
        }
        else
        {
            /* 
            ** We own the selection, but nothing is highlighted...
            */
            disJoint = True;
        }
    }
    else
    {
        /* 
        ** we don't own the selection (yet), come up with some reasonable
        ** defaults
        */
        disJoint = True; 
        oldBegin = begin;
        oldEnd   = end;        
    }


    selectInfo->begin = begin;
    selectInfo->end   = end;

    if (begin <= end)
    {
        if (selectInfo->ownPrimary == False)
        {
            if (!XtOwnSelection((Widget)tw, XA_PRIMARY, selectTime,
                                _DtTermPrimSelectConvert,
                                _DtTermPrimSelectLoseSelection,
                                (XtSelectionDoneProc) NULL))
            {
                /* 
                ** XtOwnSelection failed, make a dummy call to setSelection
                ** (with begin > end) to clear things up...
                */
                setSelection(tw, 1, -99, selectTime, False);
            }
            else
            {
                selectInfo->ownPrimary  = True;
                selectInfo->primaryTime = selectTime;
            }
        }

        /* 
        ** now highlight the currently selected text...
        */
        if (selectInfo->ownPrimary)
        {
            if (disJoint == True)
            {
                /* 
                ** the selections are disjoint, simply draw the new one
                */
                _DtTermPrimRenderRefreshTextLinear((Widget)tw, begin, end - 1);
            }
            else
            {
                if (begin != oldBegin)
                {
                    if (begin < oldBegin)
                    {
                        /* 
                        ** refresh from the new beginning to the old 
                        ** beginning
                        */
                        _DtTermPrimRenderRefreshTextLinear((Widget)tw, begin,
                                                     oldBegin - 1);
                    }
                    else if (oldBegin < begin)
                    {
                        /* 
                        ** refresh from the old beginning to the new 
                        ** beginning
                        **
                        ** NOTE: in this case we want to unhighlight
                        **       previously selected text, so we
                        **       temporarily set ownPrimary to false
                        */
                        selectInfo->ownPrimary = False;
                        _DtTermPrimRenderRefreshTextLinear((Widget)tw, oldBegin,
                                                     begin - 1);
                        selectInfo->ownPrimary = True;
                    }
                }
                if (end != oldEnd)
                {
                    if (end < oldEnd)
                    {
                        /* 
                        ** refresh from the new end to the original end
                        **
                        ** NOTE: in this case we want to unhighlight
                        **       previously selected text, so we
                        **       temporarily set ownPrimary to false
                        */
                        selectInfo->ownPrimary = False;
                        _DtTermPrimRenderRefreshTextLinear((Widget)tw, end,
                                                     oldEnd - 1);
                        selectInfo->ownPrimary = True;
                    }
                    else if (oldEnd < end)
                    {
                        /* 
                        ** refresh from the old end to the new end.
                        */
                        _DtTermPrimRenderRefreshTextLinear((Widget)tw, oldEnd,
                                                     end - 1);
                    }
                }
            }
        }
    }
    else
    {
        if (!fromLoseSelection)
        {
            XtDisownSelection((Widget)tw, XA_PRIMARY, selectTime);
        }
        selectInfo->ownPrimary = False;
    }

    selectLineBegin = selectInfo->begin / (selectInfo->columns + 1);
    selectColBegin = selectInfo->begin % (selectInfo->columns + 1);
    selectLineEnd = (selectInfo->end - 1) / (selectInfo->columns + 1);
    selectColEnd = (selectInfo->end - 1) % (selectInfo->columns + 1);

    DebugF('c', 1,
	    fprintf(stderr, "set selection units: %ld-%ld  lines: %d-%d\n",
	    selectInfo->begin, selectInfo->end,
	    selectLineBegin,
	    selectLineEnd));
    if (tw->term.tpd->useHistoryBuffer && tw->term.tpd->lastUsedHistoryRow>0) {
	if (selectLineEnd > tw->term.tpd->lastUsedHistoryRow) {
	    (void) _DtTermPrimBufferSetSelectLines(tw->term.tpd->historyBuffer,
		    selectLineBegin, selectColBegin,
		    tw->term.tpd->lastUsedHistoryRow - 1, selectInfo->columns);
	} else {
	    (void) _DtTermPrimBufferSetSelectLines(tw->term.tpd->historyBuffer,
		    selectLineBegin, selectColBegin,
		    selectLineEnd, selectColEnd);
	}
	selectLineBegin -= tw->term.tpd->lastUsedHistoryRow;
	if (selectLineBegin < 0) {
	    selectLineBegin = 0;
	    selectColBegin = 0;
	}
	selectLineEnd -= tw->term.tpd->lastUsedHistoryRow;
    }
    
    if (selectLineEnd > tw->term.tpd->lastUsedRow) {
	(void) _DtTermPrimBufferSetSelectLines(tw->term.tpd->termBuffer,
		selectLineBegin, selectColBegin,
		tw->term.tpd->lastUsedRow, selectInfo->columns);
    } else {
	(void) _DtTermPrimBufferSetSelectLines(tw->term.tpd->termBuffer,
		selectLineBegin, selectColBegin,
		selectLineEnd, selectColEnd);
    }
    Debug('c', fprintf(stderr, ">>setSelection() finishing b\n"));
}


static void
handleSelection
(
    DtTermPrimitiveWidget   tw,
    int                     x,
    int                     y,
    Time                    selectTime
)
{
    XmTextPosition   position;
    XmTextPosition   newBegin;
    XmTextPosition   newEnd;
    TermSelectInfo   selectInfo = tw->term.tpd->selectInfo;

    Debug('c', fprintf(stderr, ">>handleSelection() starting\n"));

    position = xyToPos(tw, x, y);
    newBegin = scan(tw, position, selectInfo->scanType, scanLeft,
                    1,  False);
    newEnd   = scan(tw, position, selectInfo->scanType, scanRight,
                    1,  selectInfo->scanType == XmSELECT_LINE);

    setSelection(tw, newBegin, newEnd, selectTime, False);
    
    if ((position - newBegin) <
        (newEnd - position))
    {
        selectInfo->extendDir = scanLeft;
    }
    else
    {
        selectInfo->extendDir = scanRight;
    }
    selectInfo->origBegin = newBegin;
    selectInfo->origEnd   = newEnd;
}


/************************************************************************
 *                                                                      *
 * browseScroll - timer proc that scrolls the list if the user has left *
 *              the window with the button down. If the button has been *
 *              released, call the standard click stuff.                *
 *                                                                      *
 ************************************************************************/
/* ARGSUSED */
static void
browseScroll
(
        XtPointer closure,
        XtIntervalId *id 
)
{
    Widget w = (Widget) closure;
    DtTermPrimitiveWidget   tw          = (DtTermPrimitiveWidget)w;
    DtTermPrimData          tpd         = tw->term.tpd;
    TermSelectInfo selectInfo           = tpd->selectInfo ;
    XmScrollBarWidget vsb = (XmScrollBarWidget) tw->term.verticalScrollBar;
    unsigned long interval;

    if (selectInfo->cancel) {
       selectInfo->selectID = 0;
       return;
    }

    if (!selectInfo->selectID) return;

    _DtTermPrimScrollComplete(w, True);
    if ( selectInfo->isScrollUp ) {
       if ( tpd->lastUsedRow-1 >= tpd->topRow + tw->term.rows) 
                 _DtTermPrimScrollText(w, 1);
     }
    else
       _DtTermPrimScrollText(w, -1);
    _DtTermPrimScrollComplete(w, True);
    if (selectInfo->extending)
      doExtendedSelection(w, XtLastTimestampProcessed(XtDisplay(w)));

    if (vsb)
       interval = (unsigned long) vsb->scrollBar.repeat_delay;
    else
       interval = 100;

    XSync (XtDisplay(w), False);

    selectInfo->selectID = XtAppAddTimeOut(XtWidgetToApplicationContext(w),
                                   interval, browseScroll, (XtPointer) w);
}

/* ARGSUSED */
static Boolean
CheckTimerScrolling
(
    Widget w,
    XEvent *event 
)
{
    DtTermPrimitiveWidget   tw          = (DtTermPrimitiveWidget)w;
    DtTermPrimData          tpd         = tw->term.tpd;
    TermSelectInfo          selectInfo  = tpd->selectInfo;
    XmScrollBarWidget vsb = (XmScrollBarWidget) tw->term.verticalScrollBar;
    unsigned long interval;

    selectInfo->extend.x = event->xmotion.x;
    selectInfo->extend.y = event->xmotion.y;

    if ( (event->xmotion.y > (int) tpd->offsetY) &&
        (event->xmotion.y < (int) (tpd->offsetY + tw->term.rows * 
                                                  tpd->cellHeight))) {

       if (selectInfo->selectID) {
          XtRemoveTimeOut(selectInfo->selectID);
          selectInfo->selectID = 0;
       }
    } else {
       /* above the text */
        if (event->xmotion.y <= (int) tpd->offsetY) {
           selectInfo->extend.x = 0;
           selectInfo->extend.y  = (int) (tpd->offsetY);
           selectInfo->isScrollUp = False ;

       /* below the text */
        } else if (event->xmotion.y >= (int) (tpd->offsetY + tw->term.rows *
                                                  tpd->cellHeight)) {
           selectInfo->extend.x = tw->core.width;
           selectInfo->extend.y = (int) (tpd->offsetY + tw->term.rows *
                                                  tpd->cellHeight);
           selectInfo->isScrollUp = True ;
        }

       if (vsb)
          interval = (unsigned long) vsb->scrollBar.initial_delay;
       else
          interval = 200;

       if (!selectInfo->selectID)
         selectInfo->selectID = XtAppAddTimeOut(XtWidgetToApplicationContext(w),
                                         interval, browseScroll, (XtPointer) w);
       return True;
    }
    return False;
}

/* 
** Create and initialize the selection specific information
*/
TermSelectInfo
_DtTermPrimSelectCreate
(
    Widget  w
)
{
    DtTermPrimitiveWidget   tw  = (DtTermPrimitiveWidget)w;
    DtTermPrimData          tpd = tw->term.tpd;
    TermSelectInfo          selectInfo;
    int                     i;    

    selectInfo = (TermSelectInfo)XtMalloc(sizeof(TermSelectInfoRec));
    
    selectInfo->begin         = 0;
    selectInfo->end           = 0;
    selectInfo->columns       = tw->term.columns;
    selectInfo->rows          = tpd->bufferRows + tpd->historyBufferRows;
    selectInfo->direction     = (TermScanDirection) XmTEXT_FORWARD;
    selectInfo->extend.x      = 0;
    selectInfo->extend.y      = 0;
    selectInfo->extending     = False;
    selectInfo->hint.x        = 0;
    selectInfo->hint.y        = 0;
    selectInfo->lastTime      = 0;
    selectInfo->origBegin     = 0;
    selectInfo->origEnd       = 0;
    selectInfo->ownPrimary    = False;
    selectInfo->threshold     = 5;
    selectInfo->selectID      = 0;
    selectInfo->selectType    = TermSelect_NORMAL;
    selectInfo->scanType      = defaultScanArray[0];
    selectInfo->scanArraySize = XtNumber(defaultScanArray);
    selectInfo->scanArray     = (XmTextScanType *)
                                XtMalloc(selectInfo->scanArraySize * 
                                         sizeof(XmTextScanType));
    selectInfo->cancel        = True;   /* used by scroll selection */
    selectInfo->anchor        = -1;     /* in case extend happens before set*/
    selectInfo->sel_start     = False;
    for (i = 0; i < selectInfo->scanArraySize; i++)
    {
        selectInfo->scanArray[i] = defaultScanArray[i];
    }
    
    RegisterDropSite(w);
    return(selectInfo);
}

void
_DtTermPrimSelectInitBtnEvents(Widget w) 
{
    Boolean btn1_transfer = False;
    XtVaGetValues((Widget)XmGetXmDisplay(XtDisplay(w)), "enableBtn1Transfer",
           &btn1_transfer, NULL);
    if (btn1_transfer)
        XtOverrideTranslations(w,
            XtParseTranslationTable(_DtTermEventBindingsCDE));
    if (btn1_transfer == True) /* for btn2 extend case */
        XtOverrideTranslations(w,
            XtParseTranslationTable(_DtTermEventBindingsCDEBtn2));
}

void
_DtTermPrimSelectDisown 
(
    Widget          w
)
{
    DtTermPrimitiveWidget   tw          = (DtTermPrimitiveWidget)w;
    DtTermPrimData          tpd         = tw->term.tpd;
    TermSelectInfo          selectInfo = tpd->selectInfo;

    if (selectInfo->ownPrimary == True)
    {
        XtDisownSelection(w, XA_PRIMARY, disownTime(w, selectInfo));
        selectInfo->ownPrimary = False ;
    }
}

void
_DtTermPrimSelectDestroy
(
    Widget          w,
    TermSelectInfo  selectInfo
)
{
    DtTermPrimitiveWidget   tw          = (DtTermPrimitiveWidget)w;
    DtTermPrimData          tpd         = tw->term.tpd;

    if (selectInfo->ownPrimary == True)
    {
        XtDisownSelection(w, XA_PRIMARY, disownTime(w, selectInfo));
    }
    selectInfo->ownPrimary = False ;
    XtFree((char *) selectInfo->scanArray);
    XtFree((char *) selectInfo);
    tpd->selectInfo = NULL ;
}


/* 
** determine how much (if any) of the text is selected
**
** NOTE:
**     beginCol + width will never exceed the width of the terminal
**     buffer
*/
Boolean
_DtTermPrimSelectIsInSelection
(
    Widget      w,
    int		row,
    short	startCol,
    short	width,
    short      *selWidth
)
{
    DtTermPrimitiveWidget   tw          = (DtTermPrimitiveWidget)w;
    DtTermPrimData          tpd         = tw->term.tpd;
    TermSelectInfo          selectInfo  = tpd->selectInfo;
    Boolean                 inSelection = True;
    XmTextPosition          endPosition;
    XmTextPosition          position;
    XmTextPosition          begin;
    XmTextPosition          end;

    position    = rowColToPos(tw, row, startCol);
    endPosition = position + width;

    begin = selectInfo->begin;
    end   = selectInfo->end;

    if ((begin >= endPosition) || (end <= position))
    {
        /*
        ** outside of selection range...
        */
        inSelection = False;
    }
    else
    {
        /* 
        ** we're in the selection range, clip endPosition as necessary...
        */
        if (position < begin)
        {
            /*
            ** we start to the left of the selection...
            */
            inSelection = False;
            endPosition = MIN(endPosition, begin);

        } 
        else 
        {
            /*
            ** we must be in the selection, clip endPosition as
            ** necessary...
            */
            endPosition = MIN(endPosition, end);

        }
    }

    *selWidth = endPosition - position;
    return(inSelection);
}

/*ARGSUSED*/
void
_DtTermPrimSelectDoSelection
(
    Widget      w,
    XEvent     *event,
    String     *params,
    Cardinal   *paramCount
)
{
    DtTermPrimitiveWidget  tw = (DtTermPrimitiveWidget) w;

    Debug('c', fprintf(stderr, ">>_DtTermPrimSelectDoSelection() starting\n"));

    handleSelection(tw, event->xbutton.x,  event->xbutton.y,
                    event->xbutton.time);
}               

/*ARGSUSED*/
void
_DtTermPrimSelectSetHint
(
    Widget      w,
    XEvent     *event,
    String     *params,
    Cardinal   *paramCount
)
{
    TermSelectInfo  selectInfo = 
                    ((DtTermPrimitiveWidget)w)->term.tpd->selectInfo;

    selectInfo->hint.x = event->xbutton.x;
    selectInfo->hint.y = event->xbutton.y;
}

/*ARGSUSED*/
void
_DtTermPrimSelectStart
(
    Widget      w,
    XEvent     *event,
    String     *params,
    Cardinal   *paramCount
)
{
    DtTermPrimitiveWidget   tw         = (DtTermPrimitiveWidget)w;
    TermSelectInfo          selectInfo = tw->term.tpd->selectInfo;
    XButtonEvent           *btnEvent   = (XButtonEvent *) event;
    XmTextPosition          begin;
    XmTextPosition          end;

    Debug('c', fprintf(stderr, ">>_DtTermPrimSelectStart() starting\n"));

    /* 
    ** set the selection hints, and scan type
    */
    _DtTermPrimSelectSetHint(w, event, params, paramCount);
    setScanType(w, event);

    /* 
    ** Set the current anchor point
    */
    selectInfo->anchor = xyToPos(tw, btnEvent->x, btnEvent->y);
    
    if (selectInfo->scanType != XmSELECT_POSITION ||
            (_DtTermPrimSelectGetSelection(w, &begin, &end) && begin != end)
         )
    {
        _DtTermPrimSelectDoSelection(w, event, params, paramCount);
    }
}

/*ARGSUSED*/
void
_DtTermPrimSelectGrabFocus
(
    Widget w,
    XEvent *event,
    String *params,
    Cardinal *paramCount
)
{
    DtTermPrimitiveWidget   tw       = (DtTermPrimitiveWidget)w;
    DtTermPrimData          tpd      = tw->term.tpd;
    TermSelectInfo          selectInfo = tpd->selectInfo;
    XButtonEvent           *btnEvent = (XButtonEvent *) event;

    /* setDebugFlags("c") ; */
    Debug('c', fprintf(stderr, ">>_DtTermPrimSelectGrabFocus() starting\n"));
    
    /* turn off the cursor */
    _DtTermPrimCursorOff(w);

    selectInfo->cancel = False;
    tw->term.allowOsfKeysyms = True;   /* normal dtterm doesn't honor these*/
    /* 
    ** constrain the button event to the terminal's text area
    */
    if (btnEvent->x <= (int) tpd->offsetX)
    {
        /* left */
        btnEvent->x = (int)(tpd->offsetX + 1);
    } else if (btnEvent->x >= (int)(tw->core.width - tpd->offsetX))
    {
        /* right */
        btnEvent->x = (int)(tw->core.width - tpd->offsetX - 1);
    } 

    if (btnEvent->y <= (int)tpd->offsetY)
    {
        /* above */
        btnEvent->y = (int)(tpd->offsetY + 1);
    }
    else if (btnEvent->y - ((int)(tpd->offsetY + 
                                  ((tpd->lastUsedRow - tpd->topRow) *
                                   tpd->cellHeight))) >= selectInfo->threshold)
    {
        /* below */
        btnEvent->y = (int)(tpd->offsetY + ((tpd->lastUsedRow - tpd->topRow) *
                                           tpd->cellHeight) - 1);
    }
    
    if (_XmGetFocusPolicy(w) == XmEXPLICIT)
        (void) XmProcessTraversal(w, XmTRAVERSE_CURRENT);

    _DtTermPrimSelectStart(w, event, params, paramCount);
}


static
Boolean
dragged
(
    TermSelectionHint   hint,
    XEvent             *event,
    int                 threshold
)
{
    return ((abs(hint.x - event->xbutton.x) > threshold) || 
            (abs(hint.y - event->xbutton.y) > threshold));
}

/* ARGSUSED */
static void 
doExtendedSelection
(
    Widget  w,
    Time    eventTime
) 
{
    DtTermPrimitiveWidget   tw         = (DtTermPrimitiveWidget) w;
    TermSelectInfo          selectInfo = tw->term.tpd->selectInfo;
    XmTextPosition          position;
    XmTextPosition          begin;
    XmTextPosition          end;
    XmTextPosition          cursorPos;
    float                   midPoint;

    if (selectInfo->cancel) {
          if (selectInfo->selectID) XtRemoveTimeOut(selectInfo->selectID);
          selectInfo->selectID = 0;
          return;
       }

    position = xyToPos(tw, selectInfo->extend.x, selectInfo->extend.y);

    if (!(_DtTermPrimSelectGetSelection(w, &begin, &end)) || 
        (begin == end))
    {
        begin                 = position;
        end                   = position;
        if ( selectInfo->anchor <0) selectInfo->anchor  = position;   
        selectInfo->origBegin = selectInfo->anchor;
        selectInfo->origEnd   = selectInfo->anchor;
        midPoint              = (float)selectInfo->anchor;
    }
    else 
    {
        midPoint = (float)
                  (((float)(selectInfo->origEnd - 
                             selectInfo->origBegin) / 2.0) +
                    (float)selectInfo->origBegin);
    }

    /*
    ** shift anchor and direction to opposite end of the selection
    */
    if ((float)(position) <= midPoint)
    {
        selectInfo->anchor = selectInfo->origEnd;
        if (!selectInfo->extending)
        {
             selectInfo->extendDir = scanLeft;
        }
    } 
    else if ((float)(position) > midPoint)
    {
          selectInfo->anchor = selectInfo->origBegin;
          if (!selectInfo->extending)
          {
             selectInfo->extendDir = scanRight;
          }
    } 

    selectInfo->extending = TRUE;

    /*
    ** check for change in extend direction
    */
    if ((selectInfo->extendDir == scanRight && 
         position < selectInfo->anchor) ||
        (selectInfo->extendDir == scanLeft && 
         position > selectInfo->anchor))
    {
        selectInfo->extendDir = (selectInfo->extendDir == scanRight) ? 
                                scanLeft : scanRight;

        begin = selectInfo->begin;
        end   = selectInfo->end;
    }
    
    
    if (selectInfo->extendDir == scanRight)
    {
        cursorPos = scan(tw, position, selectInfo->scanType, scanRight, 1,
                         selectInfo->scanType == XmSELECT_LINE);
        end       = cursorPos;
        begin     = selectInfo->anchor;
    } 
    else
    {
        cursorPos = scan(tw, position, selectInfo->scanType, scanLeft, 1,
                         FALSE);
        begin     = cursorPos;
        end       = selectInfo->anchor;
        if (selectInfo->scanType == XmSELECT_WORD && 
                                             (int)tw->term.tpd->cellWidth > 1)
        {
            if (position == scan (tw, begin, selectInfo->scanType, scanRight, 1,
                                  FALSE))
            {
                begin = position;
            }
        }
    }

    setSelection(tw, begin, end, eventTime, False);
}

void
_DtTermPrimSelectExtendStart(
        Widget w,
        XEvent *event,
        String *params,
        Cardinal *num_params )
{
    DtTermPrimitiveWidget   tw         = (DtTermPrimitiveWidget)w;
    TermSelectInfo          selectInfo = tw->term.tpd->selectInfo;

    selectInfo->cancel = False;
    tw->term.allowOsfKeysyms = True  ;

    _DtTermPrimSelectExtend(w, event, params, num_params);
}

/*ARGSUSED*/
void
_DtTermPrimSelectExtend
(
    Widget      w,
    XEvent     *event,
    String     *params,
    Cardinal   *paramCount
)
{
    DtTermPrimitiveWidget   tw         = (DtTermPrimitiveWidget)w;
    TermSelectInfo          selectInfo = tw->term.tpd->selectInfo;

    Debug('c', fprintf(stderr, ">>_DtTermPrimSelectExtend() starting\n"));

    /* turn off the cursor */
    _DtTermPrimCursorOff(w);

    if (_XmGetFocusPolicy(w) == XmEXPLICIT)
    (void) XmProcessTraversal(w, XmTRAVERSE_CURRENT);

    if (selectInfo->cancel) return ;  

    if ((selectInfo->hint.x > 0) || (selectInfo->hint.y > 0))
    {
        if (dragged(selectInfo->hint, event, selectInfo->threshold))
        {
            /*
            ** extend the selection
            */
            handleSelection(tw,selectInfo->hint.x,selectInfo->hint.y, 
                                     event->xbutton.time);
            selectInfo->hint.x    = 0;
            selectInfo->hint.y    = 0;
            selectInfo->extending = True;
        }
        else
        {
            /* 
            ** do nothing
            */
            return;
        }
    }
    /*
    ** check for timer scrolling here
    ** NOTE: CheckTimerScrolling(w,event) will set extend.[x|y]
    *      selectInfo->extend.x = event->xbutton.x;
    *      selectInfo->extend.y = event->xbutton.y;
    */
    if (!CheckTimerScrolling(w,event) )
       doExtendedSelection(w, event->xbutton.time);
}

/*ARGSUSED*/
void
_DtTermPrimSelectExtendEnd
(
    Widget w,
    XEvent *event,
    String *params,
    Cardinal *paramCount
)
{
    DtTermPrimitiveWidget   tw         = (DtTermPrimitiveWidget)w;
    TermSelectInfo          selectInfo = tw->term.tpd->selectInfo;

    Debug('c', fprintf(stderr, ">>_DtTermPrimSelectExtendEnd() starting\n"));
 
    selectInfo->cancel = True;   /* used by scroll selection */
    tw->term.allowOsfKeysyms = False;

    if (selectInfo->extending)
    {
        _DtTermPrimSelectGetSelection(w, &selectInfo->origBegin, 
                                         &selectInfo->origEnd);
        setSelection(tw, selectInfo->origBegin, selectInfo->origEnd, 
                                            event->xbutton.time, False);
        /* _DtTermPrimSelectExtend(w, event, params, paramCount);*/
    }
    
    if (selectInfo->selectID > 0)
    {
        XtRemoveTimeOut(selectInfo->selectID);
        selectInfo->selectID = 0;
    }
    
    selectInfo->extend.x  = 0;
    selectInfo->extend.y  = 0;
    selectInfo->extending = False;
    selectInfo->hint.x    = 0;
    selectInfo->hint.y    = 0;

    /* turn off the cursor */
    _DtTermPrimCursorOn(w);
}

/*
 * Selection paste framing and filtering adapted from xterm button.c
 * (_WriteSelectionData, removeControls, SelectionReceived). See COPYING.xterm.
 * Start the bracket only when there is text to send, and keep it open
 * across all strings returned by Xlib for this selection.
 */
static void
sendPasteText(Widget w, const char *text, size_t length, Boolean filter,
              Boolean bracket, Boolean *started)
{
    unsigned char buf[1024];
    size_t i, used = 0;

    for (i = 0; i < length; i++) {
        unsigned char ch = (unsigned char)text[i];

        if (ch == '\n')
            ch = '\r';
        if (filter && ((ch < ' ' && ch != '\r' && ch != '\t') || ch == 0x7f))
            continue;
        if (!*started) {
            if (bracket)
                DtTermSubprocSend(w, (unsigned char *)"\033[200~", 6);
            *started = True;
        }
        buf[used++] = ch;
        if (used == sizeof(buf)) {
            DtTermSubprocSend(w, buf, (int)used);
            used = 0;
        }
    }
    if (used)
        DtTermSubprocSend(w, buf, (int)used);
}

/* X11 text targets other than UTF8_STRING are converted at this boundary. */
static Atom
localeTextTarget(Display *display)
{
    char *sample = "ABC"; /* X portable character set */
    XTextProperty prop = {0};
    Atom target = None;

    if (Xutf8TextListToTextProperty(display, &sample, 1, XTextStyle, &prop)
            == Success)
        target = prop.encoding;
    if (prop.value)
        XFree(prop.value);
    return target;
}

#define MAX_TEXT_TARGETS 5

static Cardinal
textTargets(Display *display, Atom targets[MAX_TEXT_TARGETS], Boolean export)
{
    Atom utf8 = XmInternAtom(display, "UTF8_STRING", False);
    Atom compound = XmInternAtom(display, "COMPOUND_TEXT", False);
    Atom text = XmInternAtom(display, "TEXT", False);
    Atom locale = localeTextTarget(display);
    Cardinal n = 0;

    targets[n++] = utf8;
    if (locale != None && locale != utf8 && locale != compound &&
            locale != XA_STRING && locale != text &&
            (!export || !isDebugFSet('s', 2)))
        targets[n++] = locale;
    if (!export || !isDebugFSet('s', 1))
        targets[n++] = compound;
    if (!export || !isDebugFSet('s', 4))
        targets[n++] = XA_STRING;
    if (!export || !isDebugFSet('s', 3))
        targets[n++] = text;
    return n;
}

static Atom
preferredTextTarget(Display *display, const Atom *atoms, unsigned long count)
{
    Atom utf8 = XmInternAtom(display, "UTF8_STRING", False);
    Atom preferred[MAX_TEXT_TARGETS];
    unsigned long i;
    Cardinal n, k;

    /* Do not probe the X locale if the owner offers UTF-8 directly. */
    for (i = 0; i < count; ++i)
        if (atoms[i] == utf8)
            return utf8;

    n = textTargets(display, preferred, False);
    for (k = 1; k < n; ++k)
        for (i = 0; i < count; ++i)
            if (atoms[i] == preferred[k])
                return preferred[k];
    return None;
}

static Boolean
validUtf8(const unsigned char *text, size_t length)
{
    while (length) {
        int n = _DtTermUtf8Decode(text, length, NULL);

        if (n <= 0)
            return False;
        text += n;
        length -= n;
    }
    return True;
}

static Boolean
sendPaste(Widget w, XTextProperty *prop, Boolean selection)
{
    DtTermPrimData tpd = ((DtTermPrimitiveWidget)w)->term.tpd;
    Display *display = XtDisplay(w);
    Boolean bracket = selection && tpd->bracketedPaste;
    Boolean started = False;

    if (!prop->value || !prop->nitems || prop->format != 8 ||
            prop->encoding == None || prop->encoding == XT_CONVERT_FAIL)
        return False;

    if (prop->encoding == XmInternAtom(display, "UTF8_STRING", False)) {
        /* Reject malformed properties before starting any paste. */
        if (!validUtf8(prop->value, prop->nitems))
            return False;
        sendPasteText(w, (const char *)prop->value, prop->nitems,
                      selection, bracket, &started);
    } else {
        char **list = NULL;
        int i, count = 0;
        int status = Xutf8TextPropertyToTextList(display, prop, &list, &count);

        if (status >= Success) {
            for (i = 0; i < count; i++)
                sendPasteText(w, list[i], strlen(list[i]), selection,
                              bracket, &started);
        }
        if (list)
            XFreeStringList(list);
        if (status < Success)
            return False;
    }
    if (bracket && started)
        DtTermSubprocSend(w, (unsigned char *)"\033[201~", 6);
    return True;
}

static Boolean
receivePaste(Widget w, Atom type, XtPointer value, unsigned long length,
             int format, Boolean selection)
{
    XTextProperty prop = { (unsigned char *)value, type, format, length };
    Boolean accepted;

    if (_XmGetFocusPolicy(w) == XmEXPLICIT)
        (void) XmProcessTraversal(w, XmTRAVERSE_CURRENT);

    accepted = sendPaste(w, &prop, selection);
    XtFree((char *)value);
    return accepted;
}

/*ARGSUSED*/
static void
doHandleTargets(Widget w, XtPointer closure, Atom *seltype, Atom *type,
                XtPointer value, unsigned long *length, int *format)
{
    (void) receivePaste(w, *type, value, *length, *format,
                        *seltype == XA_PRIMARY);
}

/* Select a text target from the selection owner's TARGETS reply. */
/*ARGSUSED*/
static void
handleTargets(Widget w, XtPointer closure, Atom *seltype, Atom *type,
              XtPointer value, unsigned long *length, int *format)
{
    _TermSelectRec *action = (_TermSelectRec *)closure;

    if (*type == XA_ATOM && *format == 32 && value) {
        Atom target = preferredTextTarget(XtDisplay(w), (Atom *)value, *length);

        if (target != None)
            XtGetSelectionValue(w, XA_PRIMARY, target, doHandleTargets, NULL,
                                action->event->xbutton.time);
    }

    XtFree((char *)value);
    XtFree((char *)action->event);
    XtFree((char *)action);
}

static  char *
getString
(
    Widget          w,
    XmTextPosition  begin,
    XmTextPosition  end,
    size_t         *length
)
{
    DtTermPrimitiveWidget   tw         = (DtTermPrimitiveWidget) w;
    DtTermPrimData          tpd        = tw->term.tpd;
    TermSelectInfo          selectInfo = tpd->selectInfo;
    TermBuffer              tb;
    int                   beginRow, 
                            beginCol;
    int                   endRow,
                            endCol;
    int                   thisRow;
    size_t                  span;
    char                   *buffer;
    char                   *pBuf;
    int                     len;

    if (begin < 0 || end < begin)
        return NULL;
    span = (size_t)(end - begin);
    /* Positions include a newline slot per row, and each cell needs at most
       four UTF-8 bytes. XtMalloc takes a Cardinal, not a size_t. */
    if (span > (UINT_MAX - 1) / 4)
        return NULL;
    buffer = XtMalloc((Cardinal)(4 * span + 1));
    if (begin == end) {
        *buffer = '\0';
        *length = 0;
        return buffer;
    }

    beginRow = begin / (selectInfo->columns + 1);
    beginCol = begin - (beginRow * (selectInfo->columns + 1));
    endRow   = end / (selectInfo->columns + 1);
    endCol   = end - (endRow * (selectInfo->columns + 1));

    /* 
    ** Accomodate the history buffer as necessary
    */
    if (tpd->useHistoryBuffer)
    {
        beginRow -= tpd->lastUsedHistoryRow;
        endRow   -= tpd->lastUsedHistoryRow;
    }

    /*
    ** get the first (and possibly only) line of text
    */
    pBuf = buffer;
    if (beginRow == endRow)
    {
        if (beginRow < 0)
        {
            tb      = tpd->historyBuffer;
            thisRow = beginRow + tpd->lastUsedHistoryRow;
        }
        else
        {
            tb      = tpd->termBuffer;
            thisRow = beginRow;
        }
        len = _DtTermPrimBufferGetText(tb, thisRow, beginCol, 
                                       endCol - beginCol, pBuf, False);
        pBuf += len;
    }
    else
    {
        if (beginRow < 0)
        {
            tb      = tpd->historyBuffer;
            thisRow = beginRow + tpd->lastUsedHistoryRow;
        }
        else
        {
            tb      = tpd->termBuffer;
            thisRow = beginRow;
        }
        len = _DtTermPrimBufferGetText(tb, thisRow, beginCol, 
                                 selectInfo->columns - beginCol, pBuf,
                                 False);
        pBuf += len;
        
        if ( !_DtTermPrimBufferTestLineWrapFlag(tb,thisRow) ) { 
           *pBuf = '\n'; /* newline */
           pBuf++;
         }

        /* 
        ** get the middle block (if there is one)
        */
        beginRow++;
        while(beginRow < endRow)
        {
            if (beginRow < 0)
            {
                tb      = tpd->historyBuffer;
                thisRow = beginRow + tpd->lastUsedHistoryRow;
            }
            else
            {
                tb      = tpd->termBuffer;
                thisRow = beginRow;
            }
            len = _DtTermPrimBufferGetText(tb, thisRow, 0,
                                           selectInfo->columns , pBuf,
                                           False);

            pBuf += len;
            /* if (len != 0 &&  len < selectInfo->columns ) { */
            if ( !_DtTermPrimBufferTestLineWrapFlag(tb,thisRow) ) { 
               *pBuf = '\n'; /* newline */
               pBuf++;
             }
            beginRow++;
        }

        /* 
        ** get the last line 
        */
        if (endRow < 0)
        {
            tb      = tpd->historyBuffer;
            thisRow = endRow + tpd->lastUsedHistoryRow;
        }
        else
        {
            tb      = tpd->termBuffer;
            thisRow = endRow;
        }
        len = _DtTermPrimBufferGetText(tb, thisRow, 0, endCol, pBuf, 
                                       False);
        pBuf += len;
    }    
    *pBuf = '\0';
    *length = (size_t)(pBuf - buffer);

    return(buffer);
}

/* 
** Request targets from selection owner.
*/
static void
getTargets
(
    Widget      w,
    XEvent     *event,
    String     *params,
    Cardinal   *paramCount
)
{
    _TermSelectRec *tmp;
    
    tmp = (_TermSelectRec*)XtMalloc(sizeof(_TermSelectRec));

    /*
    ** Request targets from the selection owner so you can decide what to
    ** request.  The decision process and request for the selection is
    ** taken care of in handleTargets().
    */

    tmp->event = (XEvent *) XtMalloc(sizeof(XEvent));
    memcpy((void *)tmp->event, (void *)event, sizeof(XEvent));

    tmp->params     = params;
    tmp->num_params = paramCount;

    XtGetSelectionValue(w, XA_PRIMARY,
                        XmInternAtom(XtDisplay(w), "TARGETS", False),
                        handleTargets, (XtPointer)tmp, event->xbutton.time);
}

Boolean
_DtTermPrimSelectConvert
(
    Widget          w,
    Atom           *selection,
    Atom           *target,
    Atom           *type,
    XtPointer      *value,
    unsigned long  *length,
    int            *format
)
{
    Display *display = XtDisplay(w);
    Atom utf8 = XmInternAtom(display, "UTF8_STRING", False);
    Atom motifDrop = XmInternAtom(display, "_MOTIF_DROP", False);
    Atom targetsAtom = XmInternAtom(display, "TARGETS", False);
    Widget widget = w;
    XmTextPosition begin, end;
    char *text;
    size_t textLength;
    XICCEncodingStyle style;
    XTextProperty prop = {0};
    int status;

    if (*selection == motifDrop) {
        widget = NULL;
        XtVaGetValues(w, XmNclientData, &widget, NULL);
    } else if (*selection != XA_PRIMARY) {
        return False;
    }

    if (!widget || !_DtTermPrimSelectGetSelection(widget, &begin, &end))
        return False;

    if (*target == targetsAtom) {
        Atom *targets = (Atom *)XtMalloc((1 + MAX_TEXT_TARGETS) * sizeof(Atom));

        targets[0] = targetsAtom;
        *length = 1 + textTargets(display, targets + 1, True);
        *value = (XtPointer)targets;
        *type = XA_ATOM;
        *format = 32;
        return True;
    }

    if (*target == utf8) {
        text = getString(widget, begin, end, &textLength);
        if (!text)
            return False;
        *value = (XtPointer)text;
        *length = textLength;
        *type = utf8;
        *format = 8;
        return True;
    }

    if (*target == XA_STRING && !isDebugFSet('s', 4))
        style = XStringStyle;
    else if (*target == XmInternAtom(display, "COMPOUND_TEXT", False) &&
            !isDebugFSet('s', 1))
        style = XCompoundTextStyle;
    else if (*target == XmInternAtom(display, "TEXT", False) &&
            !isDebugFSet('s', 3))
        style = XStdICCTextStyle;
    else if (*target != None && !isDebugFSet('s', 2) &&
            *target == localeTextTarget(display))
        style = XTextStyle;
    else
        return False;

    text = getString(widget, begin, end, &textLength);
    if (!text)
        return False;
    status = Xutf8TextListToTextProperty(display, &text, 1, style, &prop);
    XtFree(text);
    if (status < Success || !prop.value || prop.nitems > UINT_MAX) {
        if (prop.value)
            XFree(prop.value);
        return False;
    }

    *value = XtMalloc(prop.nitems ? (Cardinal)prop.nitems : 1);
    memcpy(*value, prop.value, prop.nitems);
    *length = prop.nitems;
    *type = prop.encoding;
    *format = prop.format;
    XFree(prop.value);
    return True;
}

void
_DtTermPrimSelectLoseSelection
(
    Widget  w,
    Atom   *selection
)
{
    DtTermPrimitiveWidget   tw         = (DtTermPrimitiveWidget)w;
    TermSelectInfo          selectInfo = tw->term.tpd->selectInfo;
    Boolean		    restoreCursor = False;

    Debug('c', fprintf(stderr, ">>_DtTermPrimSelectLoseSelection() starting\n"));

    if (*selection == XA_PRIMARY && selectInfo->ownPrimary)
    {

        /* 
        ** We've lost the primary selection, make a  dummy call to 
        ** setSelection (with begin > end) to clear things up...
        */
	/* turn off the cursor */
	if (tw->term.tpd->cursorState != CURSORoff) {
	    _DtTermPrimCursorOff(w);
	    restoreCursor = True;
	}

        setSelection(tw, 1, -99, XtLastTimestampProcessed(XtDisplay(w)), True);

	/* turn on the cursor */
	if (restoreCursor) {
	    _DtTermPrimCursorOn(w);
	}
    }
    Debug('c', fprintf(stderr, ">>_DtTermPrimSelectLoseSelection() exiting\n"));
}
/*ARGSUSED*/
void
_DtTermPrimSelectBDragRelease
(
    Widget w,
    XEvent *event,
    String *params,
    Cardinal *paramCount
)
{
    TermSelectInfo  selectInfo = 
                    ((DtTermPrimitiveWidget)w)->term.tpd->selectInfo;
    XButtonEvent    *btnEvent = (XButtonEvent *) event;

    Debug('c', fprintf(stderr, ">>_DtTermPrimSelectBDragRelease() starting\n"));

    /* Work around for intrinsic bug.  Remove once bug is fixed.
    ** this is for drag/drop
    */
    XtUngrabPointer(w, btnEvent->time);

    if ( selectInfo->sel_start ) getTargets(w, event, params, paramCount);
}

/*ARGSUSED*/
void
_DtTermPrimSelectInsert
(
    Widget w,
    XEvent *event,
    String *params,
    Cardinal *paramCount
)
{
    DtTermPrimitiveWidget   tw         = (DtTermPrimitiveWidget)w;
    TermSelectInfo          selectInfo = tw->term.tpd->selectInfo;

    if (!selectInfo->cancel)
        _DtTermPrimSelectBDragRelease(w, event, params, paramCount);

    selectInfo->cancel = True  ;

    /* turn on the cursor */
    _DtTermPrimCursorOn(w);
}

Boolean
_DtTermPrimSelectIsAboveSelection
(
   Widget w,
   int row,
   short col
)
{
    DtTermPrimitiveWidget   tw          = (DtTermPrimitiveWidget)w;
    DtTermPrimData          tpd         = tw->term.tpd;
    TermSelectInfo          selectInfo  = tpd->selectInfo;
    XmTextPosition          curPos, endPos;
   
    endPos = selectInfo->end ;
    curPos = rowColToPos(tw,row,col)  ;

    if ( curPos < endPos ) 
      return(True) ;
    else
      return(False) ;
}

void
_DtTermPrimSelectResize
(
   Widget w
)
{
    DtTermPrimitiveWidget   tw          = (DtTermPrimitiveWidget)w;
    DtTermPrimData          tpd         = tw->term.tpd;
    TermSelectInfo          selectInfo  = tpd->selectInfo;
    
    _DtTermPrimSelectDisown(w) ;
    selectInfo->columns  = tw->term.columns ;
}

extern void
_DtTermPrimSelectMoveLines
(
   Widget w,
   int src,
   int dest,
   int len
)
{
    DtTermPrimitiveWidget tw = (DtTermPrimitiveWidget) w;
    TermSelectInfo selectInfo = tw->term.tpd->selectInfo;
    TermBuffer pb;
    int row;
    short col;

    if ((len <= 0) || (src == dest) || !selectInfo->ownPrimary) {
	return;
    }

    posToBufferRowCol (tw, selectInfo->begin, &pb, &row, &col);

    /* if there are no lines, etc.  return... */
    if ((len <= 0) || (src == dest) || !selectInfo->ownPrimary ||
          pb == tw->term.tpd->historyBuffer )  {
	return;
    }
    if (row >= src && row < (src + len)) {
	selectInfo->begin -= (src - dest) * (selectInfo->columns + 1);
        selectInfo->end -= (src - dest) * (selectInfo->columns + 1);
    } 
}

extern void
_DtTermPrimSelectDeleteLines
(
    Widget w,
    int src,
    int len
)
{
    DtTermPrimitiveWidget tw = (DtTermPrimitiveWidget) w;
    TermSelectInfo selectInfo = tw->term.tpd->selectInfo;
    int selectLineBegin;
    TermBuffer pb;
    int row;
    short col;

    /* if there are no lines or no selection, there is nothing to do (and
     * this is called for every line that scrolls into the history)...
     */
    if ((len <= 0) || !selectInfo->ownPrimary) {
	return;
    }

    posToBufferRowCol (tw, selectInfo->begin, &pb, &row, &col);

    /* if there are no lines, etc. return... */
    if ((len <= 0) || !selectInfo->ownPrimary ||  
            ((tw->term.tpd->scrollLockTopRow > 0 ||
              (tw->term.tpd->scrollLockBottomRow < tw->term.rows-1)) &&
              row < tw->term.tpd->scrollLockTopRow)) {
              
	return;
    }

    /* figure out what the begin line is... */
    selectLineBegin = selectInfo->begin / (selectInfo->columns + 1);

    /* if the beginning of the selection is after the source, we need to
     * move the selection up...
     */
    if (selectLineBegin > src) {
	selectInfo->begin -= len * (selectInfo->columns + 1);
        selectInfo->end -= len * (selectInfo->columns + 1);
        if (selectInfo->begin < 0) {
	    (void) _DtTermPrimSelectDisown(w);
	}
    }
}

extern void
_DtTermPrimSelectInsertLines
(
   Widget w,
   int src,
   int len
)
{
    DtTermPrimitiveWidget tw = (DtTermPrimitiveWidget) w;
    TermSelectInfo selectInfo = tw->term.tpd->selectInfo;
    int selectLineBegin;

    /* if there are no lines, return... */
    if ((len <= 0) || !selectInfo->ownPrimary)  {
	return;
    }

    /* figure out what the begin line is... */
    selectLineBegin = selectInfo->begin / (selectInfo->columns + 1);

    /* if the beginning of the selection is at or after the source, we need to
     * move the selection up...
     */
    if (selectLineBegin >= src) {
	selectInfo->begin += len * (selectInfo->columns + 1);
        selectInfo->end += len * (selectInfo->columns + 1);
    }
}

void
_DtTermPrimSelectAll
(
    Widget w,
    XEvent *event,
    String *params,
    Cardinal *paramCount
)
{
    DtTermPrimitiveWidget   tw       = (DtTermPrimitiveWidget)w;
    DtTermPrimData          tpd      = tw->term.tpd;
    TermSelectInfo          selectInfo = tpd->selectInfo;
    XmTextPosition	    begin;
    XmTextPosition	    end;
    
    /*  position not used in XmSELECT_ALL case */
    begin = scan(tw, (XmTextPosition) 0, XmSELECT_ALL, scanLeft,
                    1,  False);
    end   = scan(tw, (XmTextPosition) 0, XmSELECT_ALL, scanRight,
                    1,  selectInfo->scanType == XmSELECT_LINE);

    /* turn off the cursor */
    _DtTermPrimCursorOff(w);

    setSelection(tw, begin, end, event->xbutton.time, False);

    /* turn on the cursor */
    _DtTermPrimCursorOn(w);
}

void
_DtTermPrimSelectPage
(
    Widget w,
    XEvent *event,
    String *params,
    Cardinal *paramCount
)
{
    DtTermPrimitiveWidget   tw       = (DtTermPrimitiveWidget)w;
    XmTextPosition begin, end;

    begin = xyToPos(tw, 1, 1);
    end   = xyToPos(tw, tw->core.width-1, tw->core.height-1);

    /* turn off the cursor */
    _DtTermPrimCursorOff(w);

    setSelection(tw, begin, end, event->xbutton.time, False);

    /* turn on the cursor */
    _DtTermPrimCursorOn(w);
}
  
/*
 * DROP SITE code
 */

static XContext _DtTermDNDContext = 0;

static void
DropTransferCallback(
        Widget w,
        XtPointer closure,
        Atom *seltype,
        Atom *type,
        XtPointer value,
        unsigned long *length,
        int *format )
{
    _DtTermDropTransferRec *transfer_rec = (_DtTermDropTransferRec *)closure;

    if (*type == None) {  /* completion of the DELETE request */
        XtFree((char *)value);
        return;
    }
    if (!receivePaste(transfer_rec->widget, *type, value, *length, *format,
                      False)) {
        XtVaSetValues(w, XmNtransferStatus, XmTRANSFER_FAILURE, NULL);
        return;
    }
    if (transfer_rec->move) {
        XmDropTransferEntryRec transfer;

        transfer.client_data = (XtPointer)transfer_rec;
        transfer.target = XmInternAtom(XtDisplay(w), "DELETE", False);
        XmDropTransferAdd(w, &transfer, 1);
    }
}

static void
DeleteDropContext(
        Widget w )
{
   Display *display = XtDisplay(w); 
   Screen  *screen = XtScreen(w);

   XDeleteContext(display, (Window)screen, _DtTermDNDContext);
}

static void
SetDropContext(
        Widget w )
{
   Display *display = XtDisplay(w);
   Screen  *screen = XtScreen(w);

   _DtTermProcessLock();
   if (_DtTermDNDContext == 0)
      _DtTermDNDContext = XUniqueContext();
   _DtTermProcessUnlock();

   XSaveContext(display, (Window)screen,
                _DtTermDNDContext, (XPointer)w);
}

typedef struct _dropDestroyCBClientData { 
   _DtTermDropTransferRec *transfer_rec; 
   XtCallbackRec *dropDestroyCB; } 
dropDestroyCBClientData;

/* ARGSUSED */
static void
DropDestroyCB(
    Widget      w,
    XtPointer   clientData,
    XtPointer   callData )
{
    dropDestroyCBClientData *ptr = (dropDestroyCBClientData *) clientData;

    DeleteDropContext(w);

    if (ptr) {
      if (ptr->transfer_rec)  XtFree((char *) ptr->transfer_rec);
      if (ptr->dropDestroyCB)  XtFree((char *) ptr->dropDestroyCB);
      XtFree((char *) ptr);
    }
}

static void
HandleDrop( Widget w, XmDropProcCallbackStruct *cb )
{
    Widget drag = cb->dragContext;
    Cardinal numExportTargets = 0;
    Atom *exportTargets = NULL;
    Atom target = None;
    XmDropTransferEntryRec transfer;
    Arg args[4];
    Cardinal n = 0;
    XtCallbackRec *destroy;
    dropDestroyCBClientData *clientData;

    XtVaGetValues(drag, XmNexportTargets, &exportTargets,
                  XmNnumExportTargets, &numExportTargets, NULL);
    if (exportTargets && (cb->operation & (XmDROP_COPY | XmDROP_MOVE)))
        target = preferredTextTarget(XtDisplay(w), exportTargets,
                                     numExportTargets);

    clientData = (dropDestroyCBClientData *)XtMalloc(sizeof(*clientData));
    destroy = (XtCallbackRec *)XtCalloc(2, sizeof(*destroy));
    destroy[0].callback = DropDestroyCB;
    destroy[0].closure = (XtPointer)clientData;
    clientData->dropDestroyCB = destroy;
    clientData->transfer_rec = NULL;

    if (target != None) {
        _DtTermDropTransferRec *rec =
            (_DtTermDropTransferRec *)XtMalloc(sizeof(*rec));

        clientData->transfer_rec = rec;
        rec->widget = w;
        rec->move = (cb->operation & XmDROP_MOVE) != 0;
        transfer.client_data = (XtPointer)rec;
        transfer.target = target;
        XtSetArg(args[n], XmNdropTransfers, &transfer); n++;
        XtSetArg(args[n], XmNnumDropTransfers, 1); n++;
    } else {
        XtSetArg(args[n], XmNtransferStatus, XmTRANSFER_FAILURE); n++;
        XtSetArg(args[n], XmNnumDropTransfers, 0); n++;
    }
    XtSetArg(args[n], XmNdestroyCallback, destroy); n++;
    XtSetArg(args[n], XmNtransferProc, DropTransferCallback); n++;
    SetDropContext(w);
    XmDropTransferStart(drag, args, n);
}

/* ARGSUSED */
static void
DropProcCallback(
        Widget w,
        XtPointer client,
        XtPointer call )
{
    XmDropProcCallbackStruct *cb = (XmDropProcCallbackStruct *) call;

    if (cb->dropAction != XmDROP_HELP) {
       HandleDrop(w, cb);
    } else {
       Arg args[2];

       XtSetArg(args[0], XmNtransferStatus, XmTRANSFER_FAILURE);
       XtSetArg(args[1], XmNnumDropTransfers, 0);
       XmDropTransferStart(cb->dragContext, args, 2);
    }
}

static void
RegisterDropSite(
        Widget w )
{
    Atom targets[MAX_TEXT_TARGETS];
    Cardinal count = textTargets(XtDisplay(w), targets, False);
    Arg args[3];
    Cardinal n = 0;

    XtSetArg(args[n], XmNimportTargets, targets); n++;
    XtSetArg(args[n], XmNnumImportTargets, count); n++;
    XtSetArg(args[n], XmNdropProc, DropProcCallback); n++;
    XmDropSiteRegister(w, args, n);
}


/*
 * DRAG SITE code
 */

/* ARGSUSED */
static void
StartDrag(
        Widget w,
        XEvent *event,
        String *params,
        Cardinal *num_params )
{
    DtTermPrimitiveWidget  tw = (DtTermPrimitiveWidget) w;
    Atom targets[MAX_TEXT_TARGETS];
    Cardinal num_targets = textTargets(XtDisplay(w), targets, True);
    Widget drag_icon;
    Arg args[10];
    int n = 0;

    drag_icon = (Widget) XmeGetTextualDragIcon(w);

    n = 0;
    XtSetArg(args[n], XmNcursorBackground, tw->core.background_pixel);  n++;
    XtSetArg(args[n], XmNcursorForeground, tw->primitive.foreground);  n++;
    XtSetArg(args[n], XmNsourceCursorIcon, drag_icon);  n++; 
    XtSetArg(args[n], XmNexportTargets, targets);  n++;
    XtSetArg(args[n], XmNnumExportTargets, num_targets);  n++;
    XtSetArg(args[n], XmNconvertProc, _DtTermPrimSelectConvert);  n++;
    XtSetArg(args[n], XmNclientData, w);  n++;
    XtSetArg(args[n], XmNdragOperations, ( XmDROP_COPY)); n++;
    (void) XmDragStart(w, event, args, n);
}

static Position
GetXFromPos(Widget w, XmTextPosition pos)
{
   DtTermPrimitiveWidget  tw = (DtTermPrimitiveWidget) w;
   DtTermPrimData tpd = tw->term.tpd;
   TermBuffer pb;
   int row;
   short col;
   
   posToBufferRowCol(tw,pos,&pb,&row,&col) ;
   return(tpd->offsetX+col*tpd->cellWidth);
}

/* ARGSUSED */
void
_DtTermPrimSelectProcessBDrag(
        Widget w,
        XEvent *event,
        char **params,
        Cardinal *num_params )
{
    DtTermPrimitiveWidget  tw = (DtTermPrimitiveWidget) w;
    TermSelectInfo  selectInfo =
                    ((DtTermPrimitiveWidget)w)->term.tpd->selectInfo;
    XmTextPosition position, left, right;
    /* InputData data = tw->text.input->data; */

    selectInfo->cancel = False;
    position = xyToPos(tw, event->xbutton.x, event->xbutton.y);

    if (_DtTermPrimSelectGetSelection(w, &left, &right) &&
        (right != left)) {
       if ((position > left && position < right) 
         || (position == left &&
               event->xbutton.x > GetXFromPos(w, left))
         || (position == right &&
               event->xbutton.x < GetXFromPos(w, right))) {
           selectInfo->sel_start = False;
           StartDrag(w, event, params, num_params);
         }
        else
         {
          selectInfo->sel_start = True ;
         }
     }
    else selectInfo->sel_start = True ;
}


/* This is the menu interface for copy clipboard */
Boolean 
_DtTermPrimSelectCopyClipboard
(
    Widget w,
    Time copy_time
)
{
    XmTextPosition begin, end;
    Display *display = XtDisplay(w);
    Window window = XtWindow(w);
    char *selected;
    size_t length;
    long itemId = 0, dataId = 0;
    XmString label;
    XTextProperty prop = {0};
    int status;

    if (!_DtTermPrimSelectGetSelection(w, &begin, &end) || begin == end)
        return False;
    selected = getString(w, begin, end, &length);
    if (!selected)
        return False;

    label = XmStringCreateLocalized("XM_TERM");
    status = XmClipboardStartCopy(display, window, label, copy_time, w,
                                  NULL, &itemId);
    XmStringFree(label);
    if (status != ClipboardSuccess) {
        XtFree(selected);
        return False;
    }

    status = XmClipboardCopy(display, window, itemId, "UTF8_STRING", selected,
                             length, 0, &dataId);
    if (status != ClipboardSuccess) {
        XmClipboardCancelCopy(display, window, itemId);
        XtFree(selected);
        return False;
    }

    /* Legacy clipboard data is best effort; the UTF-8 copy stands on its own. */
    if (Xutf8TextListToTextProperty(display, &selected, 1, XStdICCTextStyle,
                                  &prop) >= Success && prop.value &&
            prop.encoding != XmInternAtom(display, "UTF8_STRING", False)) {
        char *format = XGetAtomName(display, prop.encoding);

        if (format) {
            (void) XmClipboardCopy(display, window, itemId, format, prop.value,
                                   prop.nitems, 0, &dataId);
            XFree(format);
        }
    }
    if (prop.value)
        XFree(prop.value);
    XtFree(selected);

    status = XmClipboardEndCopy(display, window, itemId);
    if (status != ClipboardSuccess)
        XmClipboardCancelCopy(display, window, itemId);
    return status == ClipboardSuccess;
}

/* This is the event interface for copy clipboard */
void
_DtTermPrimSelectCopyClipboardEventIF
(
    Widget w,
    XEvent *event,
    String *params,
    Cardinal *num_params
)
{
    _DtTermPrimSelectCopyClipboard(w,event->xkey.time) ;
}

/*
 * Retrieves the current data from the clipboard
 * and paste it at the current cursor position
 */
Boolean 
_DtTermPrimSelectPasteClipboard
(
      Widget w 
)
{
    static const char *const formats[] = { "UTF8_STRING", "COMPOUND_TEXT", "STRING" };
    Display *display = XtDisplay(w);
    Window window = XtWindow(w);
    size_t i;

    for (i = 0; i < XtNumber(formats); i++) {
        char *format = (char *)formats[i];
        unsigned long length = 0, outlength = 0;
        long privateId = 0;
        XTextProperty prop;
        Boolean accepted = False;
        int status = XmClipboardInquireLength(display, window, format, &length);

        if (status == ClipboardNoData || (status == ClipboardSuccess && !length))
            continue;
        if (status != ClipboardSuccess || length > UINT_MAX)
            return False;

        prop.value = (unsigned char *)XtMalloc((Cardinal)length);
        status = XmClipboardRetrieve(display, window, format, prop.value,
                                     length, &outlength, &privateId);
        if (status == ClipboardSuccess && outlength <= length) {
            prop.encoding = XmInternAtom(display, format, False);
            prop.format = 8;
            prop.nitems = outlength;
            accepted = sendPaste(w, &prop, True);
        }
        XtFree((char *)prop.value);
        if (status == ClipboardNoData)
            continue;
        if (status != ClipboardSuccess || outlength > length)
            return False;
        if (accepted) {
            (void) _DtTermPrimCursorOn(w);
            return True;
        }
    }
    return False;
}

/* This is the event interface for paste clipboard */
void    
_DtTermPrimSelectPasteClipboardEventIF
(
    Widget w,
    XEvent *event,
    String *params,
    Cardinal *num_params
)
{
    _DtTermPrimSelectPasteClipboard(w) ;
}

/*
 *  This is for the SUN two button mouse
 */
static Bool
LookForButton (
        Display * display,
        XEvent * event,
        XPointer arg)
{

#define DAMPING 5
#define ABS_DELTA(x1, x2) (x1 < x2 ? x2 - x1 : x1 - x2)

    if( event->type == MotionNotify)  {
        XEvent * press = (XEvent *) arg;

        if (ABS_DELTA(press->xbutton.x_root, event->xmotion.x_root) > DAMPING ||
            ABS_DELTA(press->xbutton.y_root, event->xmotion.y_root) > DAMPING)
            return(True);
    }
    else if (event->type == ButtonRelease)
        return(True);
    return(False);
}

/* ARGSUSED */
static Boolean
XmTestInSelection(
        Widget w,
        XEvent *event )
{
    DtTermPrimitiveWidget   tw          = (DtTermPrimitiveWidget)w;
    TermSelectInfo  selectInfo = tw->term.tpd->selectInfo;
    XmTextPosition position, left, right;

    position = xyToPos(tw, event->xbutton.x, event->xbutton.y);

    if ((!(_DtTermPrimSelectGetSelection(w, &left, &right) &&
        (left != right && (position > left && position < right)))
         || (position == left &&
               event->xbutton.x > GetXFromPos(w, left))
         || (position == right &&
               event->xbutton.x < GetXFromPos(w, right))) 
         ||
           /* or if it is part of a multiclick sequence */
           (event->xbutton.time > selectInfo->lastTime &&
            event->xbutton.time - selectInfo->lastTime  <
              XtGetMultiClickTime(XtDisplay((Widget)w))) )
        return(False);
    else {
        /* The determination of whether this is a transfer drag cannot be made
           until a Motion event comes in.  It is not a drag as soon as a
           ButtonUp event happens or the MultiClickTimeout expires. */
        XEvent new;

        XPeekIfEvent(XtDisplay(w), &new, LookForButton, (XPointer)event);
        switch (new.type)  {
            case MotionNotify:
               return(True);
               break;
            case ButtonRelease:
               return(False);
               break;
        }
        return(False);
    }
}

#define SELECTION_ACTION        0
#define TRANSFER_ACTION         1

/* ARGSUSED */
void
_DtTermPrimSelect2ButtonMouse(
        Widget w,
        XEvent *event,
        char **params,
        Cardinal *num_params )
{
   /*  This action happens when Button1 is pressed and the Selection
       and Transfer are integrated on Button1.  It is passed two
       parameters: the action to call when the event is a selection,
       and the action to call when the event is a transfer. */

   if (*num_params != 2 /* || !XmIsTextField(w) */)
      return;
   if (XmTestInSelection(w, event))
      XtCallActionProc(w, params[TRANSFER_ACTION], event, params, *num_params);
   else
      XtCallActionProc(w, params[SELECTION_ACTION], event, params, *num_params);
}


void
_DtTermPrimSelectProcessCancel(
        Widget w,
        XEvent *event,
        String *params,
        Cardinal *num_params )
{
    DtTermPrimitiveWidget   tw          = (DtTermPrimitiveWidget)w;
    TermSelectInfo  selectInfo = tw->term.tpd->selectInfo;


    if (!tw->term.allowOsfKeysyms) {
      _DtTermPrimActionKeyInput(w,event,params,num_params);
      return;
    }
      
    selectInfo->cancel = True ;

    /* turn off the cursor */
    _DtTermPrimCursorOff(w);

    /* reset to origLeft and origRight */
    setSelection (tw, selectInfo->origBegin, selectInfo->origEnd, 
                              event->xkey.time, False) ;

    /* turn on the cursor */
    _DtTermPrimCursorOn(w);

    if (selectInfo->selectID) {
       XtRemoveTimeOut(selectInfo->selectID);
       selectInfo->selectID = 0;
    }
}
