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
#include <strings.h>
#include <X11/X.h>
#include <Xm/XmIm.h>
#include "TermP.h"
#include "TermBuffer.h"
#include "TermColor.h"
#include "TermPrimDebug.h"
#include "TermPrimScroll.h"

static Boolean debugColors = False;
static int debugColorsAvailable = 0;

static const struct {
    const char *name;
    unsigned int fg, bg;
    unsigned int ansi[TERM_ANSI_COLORS];
} themes[] = {
    { "default", 0, 0,
      /* Legacy dtterm 0–7; bright entries from xterm charproc.c/main.h.
       * See lib/DtTerm/COPYING.xterm. */
      { 0x000000, 0xff0000, 0x00ff00, 0xffff00,
        0x0000ff, 0xff00ff, 0x00ffff, 0xffffff,
        0x7f7f7f, 0xff0000, 0x00ff00, 0xffff00,
        0x5c5cff, 0xff00ff, 0x00ffff, 0xffffff } },
    { "dark", 0xdedede, 0x1e1e1e,
      { 0x242424, 0xe06c75, 0x98c379, 0xe5c07b,
        0x61afef, 0xc678dd, 0x56b6c2, 0xdcdfe4,
        0x7f848e, 0xff8e96, 0xb1db94, 0xffd68a,
        0x84c5ff, 0xe49aff, 0x7cd5df, 0xffffff } },
    { "light", 0x202020, 0xfafafa,
      { 0x252525, 0xa4262c, 0x38641d, 0x80560b,
        0x1f5298, 0x843d8f, 0x1a646e, 0xd0d0d0,
        0x686868, 0xc2393f, 0x4e7a2b, 0x956a14,
        0x336db3, 0xa149a8, 0x227d87, 0xffffff } }
};

static unsigned int
ThemeIndex(const char *name)
{
    unsigned int i;

    if (name) {
        for (i = 0; i < XtNumber(themes); i++) {
            if (!strcasecmp(name, themes[i].name))
                return i;
        }
    }
    return 0;
}

static void
SetRgb(XColor *color, unsigned int rgb)
{
    color->red = ((rgb >> 16) & 255) * 257;
    color->green = ((rgb >> 8) & 255) * 257;
    color->blue = (rgb & 255) * 257;
    color->flags = DoRed | DoGreen | DoBlue;
}

static Boolean
AllocColor(Widget w, XColor *color)
{
    Boolean allocated;

    _DtTermProcessLock();
    allocated = (!debugColors || debugColorsAvailable > 0) &&
            XAllocColor(XtDisplay(w), w->core.colormap, color);
    if (allocated && debugColors)
        debugColorsAvailable--;
    _DtTermProcessUnlock();
    return allocated;
}

static Boolean
DebugColorsEnabled(void)
{
    Boolean enabled;

    _DtTermProcessLock();
    enabled = debugColors;
    _DtTermProcessUnlock();
    return enabled;
}

static void
FreeColor(Widget w, Colormap colormap, Pixel pixel)
{
    XFreeColors(XtDisplay(w), colormap, &pixel, 1, 0);
    _DtTermProcessLock();
    if (debugColors)
        debugColorsAvailable++;
    _DtTermProcessUnlock();
}

static void
ReleasePairs(Widget w, Colormap colormap, VtColorPair pairs, Cardinal n)
{
    Cardinal i;

    for (i = 0; i < n; i++) {
        if (pairs[i].allocated)
            FreeColor(w, colormap, pairs[i].fg.pixel);
        if (pairs[i].hbValid)
            FreeColor(w, colormap, pairs[i].hb.pixel);
    }
    memset(pairs, 0, n * sizeof(*pairs));
}

static void
InitBasePair(Widget w, VtColorPair pair, Pixel fg, Pixel bg)
{
    XColor colors[2] = { { 0 }, { 0 } };

    /* The base pair borrows pixels owned by Xt or ConfigurePalette. */
    colors[0].pixel = fg;
    colors[1].pixel = bg;
    XQueryColors(XtDisplay(w), w->core.colormap, colors, XtNumber(colors));
    pair->fg = colors[0];
    pair->bg = colors[1];
    pair->initialized = True;
}

static void
InitAnsiPair(Widget w, VtColorPair pair, const VtColorPairRec *base)
{
    /* One colormap reference suffices for both uses of an ANSI entry. */
    pair->allocated = AllocColor(w, &pair->fg);
    if (pair->allocated) {
        pair->bg = pair->fg;
    } else {
        pair->fg = base->fg;
        pair->bg = base->bg;
    }
    pair->initialized = True;
}

static void
InitHalfBright(Widget w, DtTermData td, VtColorPair pair)
{
    const XColor *fg = &pair->fg;

    if (!pair->allocated) {
        VtColorPair base = &td->colorPairs[0];

        /* A borrowed pixel has no RGB until needed for dim; a failed
         * ANSI allocation uses the same foreground as the base pair. */
        if (!td->baseFgKnown) {
            XQueryColor(XtDisplay(w), td->colorMap, &base->fg);
            td->baseFgKnown = True;
        }
        fg = &base->fg;
    }
    pair->hb.red = fg->red * 3 / 4;
    pair->hb.green = fg->green * 3 / 4;
    pair->hb.blue = fg->blue * 3 / 4;
    if (!pair->hb.red && !pair->hb.green && !pair->hb.blue)
        pair->hb.red = pair->hb.green = pair->hb.blue = 0xffff / 4;
    pair->hb.flags = DoRed | DoGreen | DoBlue;
    pair->hbValid = AllocColor(w, &pair->hb);
    pair->hbInitialized = True;
}

/* Keep 0–15 as references, including both forms of bright ANSI SGR. The
 * cube and grays from xterm 256colres.pl remain literal RGB values. */
enhValue
_DtTermColorFromIndex(unsigned int index)
{
    static const unsigned int levels[] = { 0, 95, 135, 175, 215, 255 };
    unsigned int gray;

    if (index < TERM_ANSI_COLORS)
        return index + 1;
    if (index < 232) {
        index -= 16;
        return TERM_PACK_RGB(levels[index / 36], levels[index / 6 % 6],
                levels[index % 6]);
    }
    gray = (index - 232) * 10 + 8;
    return TERM_PACK_RGB(gray, gray, gray);
}

/* Deriving channels from the visual masks follows xterm misc.c;
 * see lib/DtTerm/COPYING.xterm. Use the actual widget visual, not the
 * screen default, and only bypass the colormap on TrueColor. */
static void
InitRgbVisual(Widget w, DtTermData td)
{
    XWindowAttributes attrs;
    unsigned long masks[3];
    unsigned int i;

    if (!XtIsRealized(w))
        return;
    td->rgbVisualKnown = True;
    if (!XGetWindowAttributes(XtDisplay(w), XtWindow(w), &attrs) ||
            attrs.visual->class != TrueColor)
        return;

    masks[0] = attrs.visual->red_mask;
    masks[1] = attrs.visual->green_mask;
    masks[2] = attrs.visual->blue_mask;
    if ((masks[0] & masks[1]) || (masks[0] & masks[2]) ||
            (masks[1] & masks[2]))
        return;
    for (i = 0; i < XtNumber(masks); ++i) {
        unsigned long mask = masks[i];
        unsigned int shift = 0;
        if (!mask)
            return;
        while (!(mask & 1UL)) {
            ++shift;
            mask >>= 1;
        }
        /* Only contiguous masks, with at most X11's 16 bits per channel. */
        if (mask > 0xffffUL || (mask & (mask + 1UL)))
            return;
        td->rgbChannels[i].max = mask;
        td->rgbChannels[i].shift = shift;
    }
    td->rgbTrueColor = True;
}

static void
InitRgbFallback(Widget w, DtTermData td)
{
    unsigned int i;

    InitBasePair(w, &td->rgbFallbackPairs[0], td->defaultForeground,
            td->defaultBackground);
    for (i = 1; i < XtNumber(td->rgbFallbackPairs); i++) {
        VtColorPair pair = &td->rgbFallbackPairs[i];
        SetRgb(&pair->fg, themes[0].ansi[i - 1]);
        InitAnsiPair(w, pair, &td->rgbFallbackPairs[0]);
    }
}

Pixel
_DtTermColorPixel(Widget w, enhValue color, Boolean background, Boolean dim)
{
    DtTermData td = ((DtTermWidget) w)->vt.td;
    VtColorPair pair;
    int rgb[3];
    unsigned int i;
    Pixel pixel = 0;
    int best = 3 * 255 * 255 + 1;

    if (!(color & TERM_COLOR_RGB)) {
        if (color >= XtNumber(td->colorPairs))
            color = 0;
        pair = &td->colorPairs[color];
        if (!pair->initialized) {
            InitAnsiPair(w, pair, &td->colorPairs[0]);
            /* Preserve allocation order when simulating a full colormap. */
            if (DebugColorsEnabled())
                InitHalfBright(w, td, pair);
        }
        if (background)
            return pair->bg.pixel;
        if (dim && !pair->hbInitialized)
            InitHalfBright(w, td, pair);
        return dim && pair->hbValid ? pair->hb.pixel : pair->fg.pixel;
    }

    rgb[0] = (color >> 16) & 255;
    rgb[1] = (color >> 8) & 255;
    rgb[2] = color & 255;
    if (dim) {
        if (rgb[0] || rgb[1] || rgb[2]) {
            for (i = 0; i < XtNumber(rgb); ++i)
                rgb[i] = rgb[i] * 3 / 4;
        } else {
            rgb[0] = rgb[1] = rgb[2] = 63;
        }
    }

    if (!td->rgbVisualKnown)
        InitRgbVisual(w, td);
    if (td->rgbTrueColor) {
        for (i = 0; i < XtNumber(rgb); ++i) {
            unsigned long max = td->rgbChannels[i].max;
            unsigned long value = max == 255 ? (unsigned long) rgb[i] :
                    (rgb[i] * max + 127) / 255;
            pixel |= value << td->rgbChannels[i].shift;
        }
        return pixel;
    }

    /* Use the original fixed fallback on other visuals; in particular,
     * changing the theme or an ANSI override must not recolor RGB text. */
    if (!td->rgbFallbackPairs[0].initialized)
        InitRgbFallback(w, td);
    for (i = 0; i < XtNumber(td->rgbFallbackPairs); ++i) {
        const XColor *candidate;
        int dr, dg, db, distance;
        pair = &td->rgbFallbackPairs[i];
        candidate = background ? &pair->bg : &pair->fg;
        dr = rgb[0] - (candidate->red >> 8);
        dg = rgb[1] - (candidate->green >> 8);
        db = rgb[2] - (candidate->blue >> 8);
        distance = dr * dr + dg * dg + db * db;
        if (distance < best) {
            best = distance;
            pixel = candidate->pixel;
            if (distance == 0)
                break;
        }
    }
    return pixel;
}

static void
ReleasePalette(Widget w)
{
    DtTermData td = ((DtTermWidget) w)->vt.td;

    if (td->themePixelsAllocated) {
        FreeColor(w, td->colorMap, td->colorPairs[0].fg.pixel);
        FreeColor(w, td->colorMap, td->colorPairs[0].bg.pixel);
        td->themePixelsAllocated = False;
    }
    ReleasePairs(w, td->colorMap, td->colorPairs, XtNumber(td->colorPairs));
}

static void
ConfigurePalette(Widget w, unsigned int theme)
{
    DtTermWidget tw = (DtTermWidget) w;
    DtTermData td = tw->vt.td;
    VtColorPair base = &td->colorPairs[0];
    unsigned int i;
    XColor fg = { 0 }, bg = { 0 };

    /* Keep the effective pair in the widget fields too: blank cells,
     * Motif preedit, and an unoccupied cursor cell use these directly. */
    tw->primitive.foreground = td->defaultForeground;
    tw->core.background_pixel = td->defaultBackground;
    tw->core.background_pixmap = td->defaultBackgroundPixmap;
    if (theme != 0) {
        SetRgb(&fg, themes[theme].fg);
        SetRgb(&bg, themes[theme].bg);
        if (AllocColor(w, &fg)) {
            if (AllocColor(w, &bg)) {
                td->themePixelsAllocated = True;
                tw->primitive.foreground = fg.pixel;
                tw->core.background_pixel = bg.pixel;
                tw->core.background_pixmap = XtUnspecifiedPixmap;
            } else {
                FreeColor(w, td->colorMap, fg.pixel);
            }
        }
    }
    /* Borrow Xt's pixels or reuse the RGB values returned by XAllocColor. */
    if (td->themePixelsAllocated) {
        base->fg = fg;
        base->bg = bg;
    } else {
        base->fg.pixel = tw->primitive.foreground;
        base->bg.pixel = tw->core.background_pixel;
    }
    td->baseFgKnown = td->themePixelsAllocated;
    base->initialized = True;
    if (DebugColorsEnabled())
        InitHalfBright(w, td, base);

    for (i = 0; i < TERM_ANSI_COLORS; i++) {
        VtColorPair pair = &td->colorPairs[i + 1];
        String spec = tw->vt.colorOverrides[i];

        SetRgb(&pair->fg, themes[theme].ansi[i]);
        if (theme == 0 && spec && *spec) {
            XColor color = { 0 };

            if (XParseColor(XtDisplay(w), td->colorMap, spec, &color))
                pair->fg = color;
        }
    }
}

void
_DtTermColorInit(Widget w)
{
    DtTermWidget tw = (DtTermWidget) w;
    DtTermData td = tw->vt.td;
    unsigned int theme = ThemeIndex(tw->vt.colorTheme);
    unsigned int i;

    if (isDebugFSet('C', 0)) {
#ifdef BBA
#pragma BBA_IGNORE
#endif /* BBA */
        _DtTermProcessLock();
        debugColors = True;
        if (isDebugFSet('C', 1))
            debugColorsAvailable = 5;
        else if (isDebugFSet('C', 2))
            debugColorsAvailable = 6;
        else if (isDebugFSet('C', 3))
            debugColorsAvailable = 7;
        else if (isDebugFSet('C', 4))
            debugColorsAvailable = 8;
        _DtTermProcessUnlock();
    }

    tw->vt.colorTheme = (String) themes[theme].name;
    for (i = 0; i < TERM_ANSI_COLORS; i++)
        tw->vt.colorOverrides[i] = XtNewString(tw->vt.colorOverrides[i]);
    td->colorMap = tw->core.colormap;
    td->defaultForeground = tw->primitive.foreground;
    td->defaultBackground = tw->core.background_pixel;
    td->defaultBackgroundPixmap = tw->core.background_pixmap;
    ConfigurePalette(w, theme);
}

Boolean
_DtTermColorSetValues(Widget old, Widget w, ArgList args, Cardinal numArgs)
{
    DtTermWidget oldTw = (DtTermWidget) old;
    DtTermWidget tw = (DtTermWidget) w;
    DtTermData td = tw->vt.td;
    unsigned int theme = ThemeIndex(tw->vt.colorTheme);
    Boolean fgSet = (tw->primitive.foreground != oldTw->primitive.foreground);
    Boolean bgSet = (tw->core.background_pixel != oldTw->core.background_pixel);
    Boolean bgPixmapSet = (tw->core.background_pixmap != oldTw->core.background_pixmap);
    Boolean overridesChanged = False;
    Boolean resetFallback, update;
    Cardinal i;

    tw->vt.colorTheme = (String) themes[theme].name;
    for (i = 0; i < TERM_ANSI_COLORS; i++) {
        String spec = tw->vt.colorOverrides[i];
        String previous = oldTw->vt.colorOverrides[i];

        if (spec == previous)
            continue;
        if (spec && previous && !strcmp(spec, previous)) {
            tw->vt.colorOverrides[i] = previous;
            continue;
        }
        tw->vt.colorOverrides[i] = XtNewString(spec);
        XtFree(previous);
        overridesChanged = True;
    }

    /* Also catch explicitly setting a resource to its effective themed
     * value. That still changes what Default should restore. */
    for (i = 0; i < numArgs; i++) {
        if (!strcmp(args[i].name, XmNforeground))
            fgSet = True;
        else if (!strcmp(args[i].name, XmNbackground))
            bgSet = True;
        else if (!strcmp(args[i].name, XmNbackgroundPixmap))
            bgPixmapSet = True;
    }
    resetFallback = (td->colorMap != tw->core.colormap ||
            (fgSet && td->defaultForeground != tw->primitive.foreground) ||
            (bgSet && td->defaultBackground != tw->core.background_pixel));
    update = (tw->vt.colorTheme != oldTw->vt.colorTheme ||
            (theme == 0 && overridesChanged) || resetFallback || bgPixmapSet);
    if (!update)
        return False;

    if (XtIsRealized(w)) {
        _DtTermPrimCursorOff(w);
        _DtTermPrimScrollWait(w);
    }
    if (fgSet)
        td->defaultForeground = tw->primitive.foreground;
    if (bgSet)
        td->defaultBackground = tw->core.background_pixel;
    if (bgPixmapSet)
        td->defaultBackgroundPixmap = tw->core.background_pixmap;
    ReleasePalette(w);
    if (resetFallback)
        ReleasePairs(w, td->colorMap, td->rgbFallbackPairs,
                XtNumber(td->rgbFallbackPairs));
    td->colorMap = tw->core.colormap;
    ConfigurePalette(w, theme);

    if (XtIsRealized(w)) {
        TermGC *clear = &tw->term.tpd->clearGC;

        /* Rows that have no cells yet are drawn with this cached GC. */
        if (clear->gc && clear->foreground != tw->core.background_pixel) {
            clear->foreground = tw->core.background_pixel;
            XSetForeground(XtDisplay(w), clear->gc, clear->foreground);
        }
        if (tw->core.background_pixmap == XtUnspecifiedPixmap)
            XSetWindowBackground(XtDisplay(w), XtWindow(w),
                    tw->core.background_pixel);
        else
            XSetWindowBackgroundPixmap(XtDisplay(w), XtWindow(w),
                    tw->core.background_pixmap);
        XmImVaSetValues(w, XmNforeground, tw->primitive.foreground,
                XmNbackground, tw->core.background_pixel,
                XmNbackgroundPixmap, tw->core.background_pixmap, NULL);
    }
    /* Xt requests one expose; the existing renderer recolors the viewport
     * (including selection and cursor), without touching either buffer. */
    return True;
}

void
_DtTermColorDestroy(Widget w)
{
    DtTermWidget tw = (DtTermWidget) w;
    DtTermData td = tw->vt.td;
    unsigned int i;

    ReleasePalette(w);
    ReleasePairs(w, td->colorMap, td->rgbFallbackPairs,
            XtNumber(td->rgbFallbackPairs));
    for (i = 0; i < TERM_ANSI_COLORS; i++) {
        XtFree(tw->vt.colorOverrides[i]);
        tw->vt.colorOverrides[i] = NULL;
    }
}
