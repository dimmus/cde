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

#ifndef _XOPEN_SOURCE
#define _XOPEN_SOURCE 600
#endif

#include "TermHeader.h"
#include "TermPrimP.h"
#include "TermPrimBufferP.h"
#include "TermPrimDebug.h"
#include "TermPrimRenderP.h"
#include "TermPrimRenderFont.h"
#include <wchar.h>

#ifdef DTTERM_HAVE_XFT
#include <X11/Shell.h>
#include <X11/StringDefs.h>
#include <X11/Xft/Xft.h>
#endif

/* is this character in the font?... */
static Boolean
fontHasChar(XFontStruct *fs, unsigned int byte1, unsigned int byte2)
{
    XCharStruct *cs;

    if ((byte1 < fs->min_byte1) || (byte1 > fs->max_byte1) ||
	    (byte2 < fs->min_char_or_byte2) ||
	    (byte2 > fs->max_char_or_byte2)) {
	return(False);
    }
    if (!fs->per_char) {
	return(True);
    }
    cs = &fs->per_char[(byte1 - fs->min_byte1) *
	    (fs->max_char_or_byte2 - fs->min_char_or_byte2 + 1) +
	    (byte2 - fs->min_char_or_byte2)];
    return(cs->width || cs->lbearing || cs->rbearing || cs->ascent ||
	    cs->descent);
}

/* Map each Unicode cell to a core font glyph. A missing glyph uses the
 * font's default character, and a continuation maps to a blank cell. */
static void
wcToFontChars(XFontStruct *fs, const wchar_t *wcs, int len, XChar2b *out)
{
    unsigned int defByte1 = 0;
    unsigned int defByte2 = ' ';
    int i;

    if (fontHasChar(fs, fs->default_char >> 8, fs->default_char & 0xff)) {
	defByte1 = fs->default_char >> 8;
	defByte2 = fs->default_char & 0xff;
    }

    for (i = 0; i < len; i++) {
	unsigned long code = (unsigned long) wcs[i];
	unsigned int byte1, byte2;

	if (wcs[i] == TermCELL_CONT)
	    code = ' ';
	byte1 = code <= 0xffff ? code >> 8 : 0x100;
	byte2 = code & 0xff;
	if (!fontHasChar(fs, byte1, byte2)) {
	    byte1 = defByte1;
	    byte2 = defByte2;
	}
	out[i].byte1 = byte1;
	out[i].byte2 = byte2;
    }
}

static void
drawFontString(Display *display, Drawable d, GC gc, int x, int y,
		Boolean image, Boolean twoByte, char *string,
		XChar2b *string16, int len)
{
    if (!twoByte) {
	if (image) {
	    (void) XDrawImageString(display, d, gc, x, y, string, len);
	} else {
	    (void) XDrawString(display, d, gc, x, y, string, len);
	}
    } else {
	if (image) {
	    (void) XDrawImageString16(display, d, gc, x, y, string16, len);
	} else {
	    (void) XDrawString16(display, d, gc, x, y, string16, len);
	}
    }
}

static void
FontRenderFunction(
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
    XGCValues values;
    unsigned long valueMask;
    XFontStruct *fontStruct = (XFontStruct *) font->fontInfo;
    XChar2b string16Buffer[256];
    XChar2b *string16 = string16Buffer;
    char *string8;
    const wchar_t *cells = (const wchar_t *) string;
    Boolean twoByte = fontStruct->min_byte1 != 0 || fontStruct->max_byte1 != 0;
    Boolean fixed = fontStruct->min_bounds.width == tpd->cellWidth &&
	fontStruct->max_bounds.width == tpd->cellWidth;
    Boolean image = fixed && fontStruct->ascent == tpd->ascent &&
	fontStruct->ascent + fontStruct->descent == tpd->cellHeight;
    int i;

    if (len > XtNumber(string16Buffer))
	string16 = (XChar2b *) XtMalloc(len * sizeof(XChar2b));
    string8 = (char *) string16;
    wcToFontChars(fontStruct, cells, len, string16);
    if (!twoByte) {
	for (i = 0; i < len; i++)
	    string8[i] = (char) string16[i].byte2;
    }

    /* set the renderGC... */
    valueMask = (unsigned long) 0;

    /* set the foreground... */
    if (TermIS_SECURE(flags)) {
	if (tpd->renderGC.foreground != bg) {
	    tpd->renderGC.foreground = bg;
	    values.foreground = bg;
	    valueMask |= GCForeground;
	}
    } else {
	if (tpd->renderGC.foreground != fg) {
	    tpd->renderGC.foreground = fg;
	    values.foreground = fg;
	    valueMask |= GCForeground;
	}
    }

    /* set background... */
    if (tpd->renderGC.background != bg) {
	tpd->renderGC.background = bg;
	values.background = bg;
	valueMask |= GCBackground;
    }

    /* set the font for renderGC if necessary */
    if (tpd->renderGC.fid != fontStruct->fid) {
	tpd->renderGC.fid = fontStruct->fid;
	values.font = fontStruct->fid;
	valueMask |= GCFont;
    }

    if (valueMask) {
	(void) XChangeGC(XtDisplay(w), tpd->renderGC.gc, valueMask,
		&values);
    }

    /* draw image string a line of text... */
    if (isDebugFSet('t', 1)) {
#ifdef	BBA
#pragma BBA_IGNORE
#endif	/*BBA*/
	/* Fill in the text area so we can see what is going to
	 * be displayed...
	 */
	(void) XFillRectangle(XtDisplay(w),
		XtWindow(w),
		tpd->renderGC.gc,
		x,
		y,
		tpd->cellWidth * len,
		tpd->cellHeight);
	(void) XSync(XtDisplay(w), False);
	(void) shortSleep(100000);
    }
			
    if (!image) {
	if (tpd->renderReverseGC.foreground != bg) {
	    tpd->renderReverseGC.foreground = bg;
	    XSetForeground(XtDisplay(w), tpd->renderReverseGC.gc, bg);
	}
	XFillRectangle(XtDisplay(w), XtWindow(w), tpd->renderReverseGC.gc,
		x, y, len * tpd->cellWidth, tpd->cellHeight);
    }
    if (fixed) {
	drawFontString(XtDisplay(w), XtWindow(w), tpd->renderGC.gc,
		x, y + tpd->ascent, image, twoByte, string8, string16, len);
	if (TermIS_OVERSTRIKE(flags)) {
	    drawFontString(XtDisplay(w), XtWindow(w), tpd->renderGC.gc,
		    x + 1, y + tpd->ascent, False, twoByte, string8, string16, len);
	}
    } else {
	/* Fallback glyphs, double-width glyphs, and combining glyphs in
	 * variable-advance core fonts must not move following cells. */
	for (i = 0; i < len; i++) {
	    int pos = x + i * tpd->cellWidth;

	    if (cells[i] == TermCELL_CONT || cells[i] == L' ')
		continue;
	    drawFontString(XtDisplay(w), XtWindow(w), tpd->renderGC.gc,
		    pos, y + tpd->ascent, False, twoByte, string8 + i, string16 + i, 1);
	    if (TermIS_OVERSTRIKE(flags)) {
		drawFontString(XtDisplay(w), XtWindow(w), tpd->renderGC.gc,
			pos + 1, y + tpd->ascent, False, twoByte,
			string8 + i, string16 + i, 1);
	    }
	}
    }

    /* handle the underline enhancement... */
    /* draw the underline... */
    if (TermIS_UNDERLINE(flags)) {
	XDrawLine(XtDisplay(w),			/* Display		*/
		XtWindow(w),			/* Window		*/
		tpd->renderGC.gc,		/* GC			*/
		x,				/* X1			*/
		y + tpd->cellHeight - 1,		/* Y1			*/
		x + len * tpd->cellWidth - 1,	/* X2			*/
		y + tpd->cellHeight - 1);	/* Y2			*/
    }

    if (string16 != string16Buffer) {
	(void) XtFree((char *) string16);
    }
}

static void
FontDestroyFunction(
    Widget		  w,
    TermFont		  font
)
{
    (void) XtFree((char *) font);
}

static void
FontExtentsFunction(
    Widget		  w,
    TermFont		  font,
    unsigned char	 *string,
    int			  len,
    int			 *widthReturn,
    int			 *heightReturn,
    int			 *ascentReturn
)
{
    XFontStruct *fontStruct = (XFontStruct *) font->fontInfo;

    if (widthReturn) {
	*widthReturn = len * fontStruct->max_bounds.width;
    }
    if (heightReturn) {
	*heightReturn = fontStruct->ascent + fontStruct->descent;
    }
    if (ascentReturn) {
	*ascentReturn = fontStruct->ascent;
    }
    return;
}

TermFont
_DtTermPrimRenderFontCreate(
    Widget		  w,
    XFontStruct		 *fontStruct
)
{
    TermFont termFont;

    termFont = (TermFont) XtMalloc(sizeof(TermFontRec));
    termFont->renderFunction = FontRenderFunction;
    termFont->destroyFunction = FontDestroyFunction;
    termFont->extentsFunction = FontExtentsFunction;
    termFont->fontInfo = (XtPointer) fontStruct;

    return(termFont);
}

#ifdef DTTERM_HAVE_XFT

#define XFT_COLOR_SLOTS 64
#define XFT_GLYPH_SLOTS 512
#define XFT_FALLBACK_SLOTS 8
#define XFT_BATCH_SIZE 128

typedef struct {
    XftFont *font;                 /* borrowed from the widget's font slots */
    FcChar32 code;
    FT_UInt glyph;
    Boolean bold;
} DtTermXftGlyph;

typedef struct {
    Pixel pixel;
    XftColor color;
    Boolean valid;
} DtTermXftColor;

struct _DtTermXft {
    XftFont *normal, *bold;
    FcPattern *pattern;
    XftFont *fallbacks[XFT_FALLBACK_SLOTS];
    unsigned int numFallbacks;
    XftDraw *draw;
    Visual *visual;
    Colormap colormap;
    int width, height, ascent;
    DtTermXftColor colors[XFT_COLOR_SLOTS];
    DtTermXftGlyph glyphs[XFT_GLYPH_SLOTS];
};

/* The primitive creates its window with CopyFromParent. Before realization,
 * use the visual of its nearest X window, or the enclosing shell's visual. */
static Visual *
terminalVisual(Widget w)
{
    Visual *visual = NULL;
    Widget parent;

    for (parent = w; parent; parent = XtParent(parent)) {
	if (XtIsRealized(parent)) {
	    XWindowAttributes attributes;
	    if (XGetWindowAttributes(XtDisplay(w), XtWindow(parent), &attributes))
		return attributes.visual;
	    return NULL;
	}
	if (XtIsShell(parent)) {
	    XtVaGetValues(parent, XtNvisual, &visual, NULL);
	    break;
	}
    }
    return visual ? visual : DefaultVisualOfScreen(XtScreen(w));
}

static Boolean
usableVisual(Widget w, Visual *visual)
{
    return visual && FcInit() && XftDefaultHasRender(XtDisplay(w)) &&
	XRenderFindVisualFormat(XtDisplay(w), visual) != NULL;
}

Boolean
_DtTermPrimXftAvailable(Widget w)
{
    return usableVisual(w, terminalVisual(w));
}

static XftFont *
matchFont(Widget w, const FcPattern *request, int weight, FcChar32 code)
{
    Display *dpy = XtDisplay(w);
    FcPattern *pattern = FcPatternDuplicate(request);
    FcPattern *match;
    FcResult result;
    XftFont *font;

    if (!pattern)
	return NULL;
    if (weight != FC_WEIGHT_REGULAR) {
	FcPatternDel(pattern, FC_WEIGHT);
	FcPatternAddInteger(pattern, FC_WEIGHT, weight);
    }
    if (code) {
	FcCharSet *chars = FcCharSetCreate();
	if (!chars || !FcCharSetAddChar(chars, code)) {
	    if (chars)
		FcCharSetDestroy(chars);
	    FcPatternDestroy(pattern);
	    return NULL;
	}
	FcPatternDel(pattern, FC_CHARSET);
	FcPatternAddCharSet(pattern, FC_CHARSET, chars);
	FcCharSetDestroy(chars);
    }
    match = XftFontMatch(dpy, XScreenNumberOfScreen(XtScreen(w)), pattern,
	    &result);
    FcPatternDestroy(pattern);
    if (!match)
	return NULL;
    font = XftFontOpenPattern(dpy, match);
    if (!font)
	FcPatternDestroy(match);
    return font;
}

void
_DtTermPrimXftDestroy(Widget w)
{
    struct termData *tpd = ((DtTermPrimitiveWidget) w)->term.tpd;
    struct _DtTermXft *xft = tpd->xft;
    Display *dpy = XtDisplay(w);
    unsigned int i;

    if (!xft)
	return;
    if (xft->draw)
	XftDrawDestroy(xft->draw);
    for (i = 0; i < xft->numFallbacks; i++)
	XftFontClose(dpy, xft->fallbacks[i]);
    if (xft->bold)
	XftFontClose(dpy, xft->bold);
    XftFontClose(dpy, xft->normal);
    FcPatternDestroy(xft->pattern);
    XtFree((char *) xft);
    tpd->xft = NULL;
}

/* True if either the old or new face uses Xft (the window needs repainting). */
Boolean
_DtTermPrimXftSetFont(Widget w)
{
    DtTermPrimitiveWidget tw = (DtTermPrimitiveWidget) w;
    struct _DtTermXft *xft;
    Boolean changed = (tw->term.tpd->xft != NULL);
    FcPattern *pattern;
    XftFont *normal;
    XGlyphInfo extents;
    const FcChar32 gridChar = '0';
    Visual *visual;
    int width, height;

    _DtTermPrimXftDestroy(w);
    if (!*tw->term.faceName)
	return changed;
    visual = terminalVisual(w);
    if (!usableVisual(w, visual))
	return changed;
    pattern = FcNameParse((const FcChar8 *) tw->term.faceName);
    if (!pattern)
	return changed;
    /* A fontconfig pattern can contain a size; the Xt resource takes precedence. */
    FcPatternDel(pattern, FC_SIZE);
    FcPatternDel(pattern, FC_PIXEL_SIZE);
    FcPatternAddDouble(pattern, FC_SIZE, tw->term.faceSize);
    normal = matchFont(w, pattern, FC_WEIGHT_REGULAR, 0);
    if (!normal) {
	FcPatternDestroy(pattern);
	return changed;
    }

    XftTextExtents32(XtDisplay(w), normal, &gridChar, 1, &extents);
    width = extents.xOff > 0 ? extents.xOff : normal->max_advance_width;
    height = normal->ascent + normal->descent;
    if (width <= 0 || width > 32767 || height <= 0 || height > 32767 ||
	    normal->ascent <= 0 || normal->descent < 0) {
	XftFontClose(XtDisplay(w), normal);
	FcPatternDestroy(pattern);
	return changed;
    }

    xft = (struct _DtTermXft *) XtCalloc(1, sizeof(*xft));
    xft->pattern = pattern;
    xft->visual = visual;
    xft->normal = normal;
    xft->bold = matchFont(w, pattern, FC_WEIGHT_BOLD, 0);
    xft->width = width;
    xft->height = height;
    xft->ascent = normal->ascent;
    tw->term.tpd->xft = xft;
    return True;
}

Boolean
_DtTermPrimXftGetMetrics(Widget w, int *width, int *height, int *ascent)
{
    struct _DtTermXft *xft = ((DtTermPrimitiveWidget) w)->term.tpd->xft;

    if (!xft)
	return False;
    *width = xft->width;
    *height = xft->height;
    *ascent = xft->ascent;
    return True;
}

static XftColor *
renderColor(Widget w, struct _DtTermXft *xft, Pixel pixel)
{
    DtTermXftColor *entry = &xft->colors[(pixel ^ (pixel >> 8) ^
	    (pixel >> 16)) % XFT_COLOR_SLOTS];

    if (!entry->valid || entry->pixel != pixel) {
	XColor rgb;

	rgb.pixel = pixel;
	XQueryColor(XtDisplay(w), xft->colormap, &rgb);
	entry->pixel = pixel;
	entry->color.pixel = pixel;
	entry->color.color.red = rgb.red;
	entry->color.color.green = rgb.green;
	entry->color.color.blue = rgb.blue;
	entry->color.color.alpha = 0xffff;
	entry->valid = True;
    }
    return &entry->color;
}

static DtTermXftGlyph *
renderGlyph(Widget w, struct _DtTermXft *xft, FcChar32 code, Boolean bold)
{
    DtTermXftGlyph *entry = &xft->glyphs[((code * 17) ^
	    (bold ? XFT_GLYPH_SLOTS / 2 : 0)) % XFT_GLYPH_SLOTS];
    Display *dpy = XtDisplay(w);
    XftFont *primary = (bold && xft->bold) ? xft->bold : xft->normal;
    XftFont *font = primary;
    FT_UInt glyph;
    unsigned int i;

    if (entry->font && entry->code == code && entry->bold == bold)
	return entry;
    glyph = XftCharIndex(dpy, font, code);
    if (!glyph && font != xft->normal) {
	font = xft->normal;
	glyph = XftCharIndex(dpy, font, code);
    }
    for (i = 0; !glyph && i < xft->numFallbacks; i++) {
	font = xft->fallbacks[i];
	glyph = XftCharIndex(dpy, font, code);
    }
    if (!glyph && xft->numFallbacks < XFT_FALLBACK_SLOTS) {
	font = matchFont(w, xft->pattern,
		bold ? FC_WEIGHT_BOLD : FC_WEIGHT_REGULAR, code);
	if (font) {
	    glyph = XftCharIndex(dpy, font, code);
	    if (glyph)
		xft->fallbacks[xft->numFallbacks++] = font;
	    else
		XftFontClose(dpy, font);
	}
    }
    if (!glyph) {
	font = primary;
	glyph = XftCharIndex(dpy, font, 0xfffd);
	if (!glyph)
	    glyph = XftCharIndex(dpy, font, '?');
    }
    entry->font = font;
    entry->glyph = glyph;
    entry->code = code;
    entry->bold = bold;
    return entry;
}

Boolean
_DtTermPrimXftRender(Widget w, TermFont font, Pixel fg, Pixel bg,
	unsigned long flags, int x, int y, const void *cells, int columns)
{
    DtTermPrimitiveWidget tw = (DtTermPrimitiveWidget) w;
    struct termData *tpd = tw->term.tpd;
    struct _DtTermXft *xft = tpd->xft;
    XftGlyphFontSpec specs[XFT_BATCH_SIZE];
    XRectangle clip;
    XftColor foreground;
    Boolean bold, overstrike;
    int n = 0, col;

    if (!xft || !columns)
	return False;
    /* The DEC graphics font must continue to draw its built-in vectors. */
    bold = (font == tpd->boldTermFont || font == tpd->defaultBoldTermFont);
    if (!bold && font != tpd->termFont && font != tpd->defaultTermFont)
	return False;
    if (!xft->draw || XftDrawDrawable(xft->draw) != XtWindow(w) ||
	    xft->colormap != tw->core.colormap) {
	Visual *visual = terminalVisual(w);
	if (!usableVisual(w, visual))
	    return False;
	if (xft->draw)
	    XftDrawDestroy(xft->draw);
	xft->visual = visual;
	xft->colormap = tw->core.colormap;
	xft->draw = XftDrawCreate(XtDisplay(w), XtWindow(w), visual, xft->colormap);
	memset(xft->colors, 0, sizeof(xft->colors));
	if (!xft->draw)
	    return False;
    }

    clip.x = x;
    clip.y = y;
    clip.width = columns * tpd->cellWidth;
    clip.height = tpd->cellHeight;
    if (!XftDrawSetClipRectangles(xft->draw, 0, 0, &clip, 1))
	return False;
    XftDrawRect(xft->draw, renderColor(w, xft, bg), x, y,
	    clip.width, clip.height);
    foreground = *renderColor(w, xft, fg);
    overstrike = TermIS_OVERSTRIKE(flags) || (bold && !xft->bold);
    for (col = 0; col < columns; col++) {
	DtTermXftGlyph *glyph;
	wchar_t wc = ((const wchar_t *) cells)[col];
	FcChar32 code = (FcChar32) wc;

	if (wc == TermCELL_CONT || code == ' ')
	    continue;
	if (code > 0x10ffff || (code >= 0xd800 && code <= 0xdfff))
	    code = 0xfffd;
	glyph = renderGlyph(w, xft, code, bold);
	specs[n].font = glyph->font;
	specs[n].glyph = glyph->glyph;
	/* Do not let Xft advances or a fallback font's metrics move the grid. */
	specs[n].x = x + col * tpd->cellWidth;
	specs[n].y = y + tpd->ascent;
	n++;
	if (overstrike) {
	    specs[n] = specs[n - 1];
	    specs[n].x++;
	    n++;
	}
	if (n >= XFT_BATCH_SIZE - 1) {
	    XftDrawGlyphFontSpec(xft->draw, &foreground, specs, n);
	    n = 0;
	}
    }
    if (n)
	XftDrawGlyphFontSpec(xft->draw, &foreground, specs, n);
    if (TermIS_UNDERLINE(flags))
	XftDrawRect(xft->draw, &foreground, x, y + tpd->cellHeight - 1,
		clip.width, 1);
    return True;
}

#else /* !DTTERM_HAVE_XFT */

Boolean
_DtTermPrimXftAvailable(Widget w)
{
    return False;
}

Boolean
_DtTermPrimXftSetFont(Widget w)
{
    return False;
}

void
_DtTermPrimXftDestroy(Widget w)
{
}

Boolean
_DtTermPrimXftGetMetrics(Widget w, int *width, int *height, int *ascent)
{
    return False;
}

Boolean
_DtTermPrimXftRender(Widget w, TermFont font, Pixel fg, Pixel bg,
	unsigned long flags, int x, int y, const void *cells, int columns)
{
    return False;
}

#endif /* DTTERM_HAVE_XFT */
