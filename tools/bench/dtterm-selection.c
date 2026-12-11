/* UTF8_STRING-only X11 selection fixture for dtterm-regress.py. */
#include <stdio.h>
#include <stdlib.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>

int
main(int argc, char **argv)
{
    unsigned char data[4096];
    size_t len;
    Display *dpy;
    Window win;
    Atom selection, targets, utf8, supported[2];
    XEvent event;

    if (argc != 2)
        return EXIT_FAILURE;
    len = fread(data, 1, sizeof(data), stdin);
    if (ferror(stdin) || len == sizeof(data))
        return EXIT_FAILURE;
    dpy = XOpenDisplay(NULL);
    if (!dpy)
        return EXIT_FAILURE;
    win = XCreateSimpleWindow(dpy, DefaultRootWindow(dpy), 0, 0, 1, 1,
                              0, 0, 0);
    selection = XInternAtom(dpy, argv[1], False);
    supported[0] = targets = XInternAtom(dpy, "TARGETS", False);
    supported[1] = utf8 = XInternAtom(dpy, "UTF8_STRING", False);
    XSetSelectionOwner(dpy, selection, win, CurrentTime);
    if (XGetSelectionOwner(dpy, selection) != win)
        return EXIT_FAILURE;
    puts("ready");
    fflush(stdout);

    for (;;) {
        XSelectionRequestEvent *req;
        Atom prop;
        XEvent reply = {0};

        XNextEvent(dpy, &event);
        if (event.type == SelectionClear)
            break;
        if (event.type != SelectionRequest)
            continue;
        req = &event.xselectionrequest;
        prop = req->property == None ? req->target : req->property;
        reply.xselection.type = SelectionNotify;
        reply.xselection.display = dpy;
        reply.xselection.requestor = req->requestor;
        reply.xselection.selection = req->selection;
        reply.xselection.target = req->target;
        reply.xselection.time = req->time;
        reply.xselection.property = None;
        if (req->target == targets) {
            XChangeProperty(dpy, req->requestor, prop, XA_ATOM, 32,
                            PropModeReplace, (unsigned char *)supported, 2);
            reply.xselection.property = prop;
        } else if (req->target == utf8) {
            XChangeProperty(dpy, req->requestor, prop, utf8, 8,
                            PropModeReplace, data, (int)len);
            reply.xselection.property = prop;
        }
        XSendEvent(dpy, req->requestor, False, 0, &reply);
        XFlush(dpy);
    }
    XCloseDisplay(dpy);
    return EXIT_SUCCESS;
}
