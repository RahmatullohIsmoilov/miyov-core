// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2026 The MiyovUI Authors
//
// libX11, opened at run time.

#ifndef MIYOV_COMMON_LINUX_X11_DYN_HPP
#define MIYOV_COMMON_LINUX_X11_DYN_HPP

#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

#include "dyn_library.hpp"

#define MV_X11_FUNCTIONS(X) \
    X(XAllocSizeHints) \
    X(XChangeProperty) \
    X(XCheckTypedWindowEvent) \
    X(XCloseDisplay) \
    X(XCloseIM) \
    X(XConvertSelection) \
    X(XCopyArea) \
    X(XCreateColormap) \
    X(XCreateFontCursor) \
    X(XCreateGC) \
    X(XCreateIC) \
    X(XCreateImage) \
    X(XCreatePixmap) \
    X(XCreateWindow) \
    X(XDefineCursor) \
    X(XDeleteProperty) \
    X(XDestroyIC) \
    X(XDestroyWindow) \
    X(XEventsQueued) \
    X(XFilterEvent) \
    X(XFlush) \
    X(XFree) \
    X(XFreeColormap) \
    X(XFreeCursor) \
    X(XFreeGC) \
    X(XFreePixmap) \
    X(XGetAtomName) \
    X(XGetICValues) \
    X(XGetIMValues) \
    X(XGetSelectionOwner) \
    X(XGetWindowAttributes) \
    X(XGetWindowProperty) \
    X(XGrabKeyboard) \
    X(XGrabPointer) \
    X(XGrabServer) \
    X(XIconifyWindow) \
    X(XInternAtom) \
    X(XInternAtoms) \
    X(XLocaleOfIM) \
    X(XLookupString) \
    X(XMapRaised) \
    X(XMapWindow) \
    X(XMatchVisualInfo) \
    X(XMoveResizeWindow) \
    X(XNextEvent) \
    X(XOpenDisplay) \
    X(XOpenIM) \
    X(XPending) \
    X(XPutImage) \
    X(XQueryPointer) \
    X(XRegisterIMInstantiateCallback) \
    X(XResizeWindow) \
    X(XSelectInput) \
    X(XSendEvent) \
    X(XSetClassHint) \
    X(XSetErrorHandler) \
    X(XSetICFocus) \
    X(XSetICValues) \
    X(XSetIMValues) \
    X(XSetInputFocus) \
    X(XSetLocaleModifiers) \
    X(XSetSelectionOwner) \
    X(XSetTransientForHint) \
    X(XSetWMNormalHints) \
    X(XSetWMProtocols) \
    X(XStoreName) \
    X(XSupportsLocale) \
    X(XTranslateCoordinates) \
    X(XUngrabKeyboard) \
    X(XUngrabPointer) \
    X(XUngrabServer) \
    X(XUnregisterIMInstantiateCallback) \
    X(XUnsetICFocus) \
    X(XVaCreateNestedList) \
    X(XkbKeycodeToKeysym) \
    X(XkbSetDetectableAutoRepeat) \
    X(XmbResetIC) \
    X(Xutf8LookupString)

namespace miyov::dyn {
MV_DYN_LIBRARY(X11Library, "libX11.so.6", MV_X11_FUNCTIONS);
inline X11Library x11;
} // namespace miyov::dyn

#define XAllocSizeHints (::miyov::dyn::x11.XAllocSizeHints)
#define XChangeProperty (::miyov::dyn::x11.XChangeProperty)
#define XCheckTypedWindowEvent (::miyov::dyn::x11.XCheckTypedWindowEvent)
#define XCloseDisplay (::miyov::dyn::x11.XCloseDisplay)
#define XCloseIM (::miyov::dyn::x11.XCloseIM)
#define XConvertSelection (::miyov::dyn::x11.XConvertSelection)
#define XCopyArea (::miyov::dyn::x11.XCopyArea)
#define XCreateColormap (::miyov::dyn::x11.XCreateColormap)
#define XCreateFontCursor (::miyov::dyn::x11.XCreateFontCursor)
#define XCreateGC (::miyov::dyn::x11.XCreateGC)
#define XCreateIC (::miyov::dyn::x11.XCreateIC)
#define XCreateImage (::miyov::dyn::x11.XCreateImage)
#define XCreatePixmap (::miyov::dyn::x11.XCreatePixmap)
#define XCreateWindow (::miyov::dyn::x11.XCreateWindow)
#define XDefineCursor (::miyov::dyn::x11.XDefineCursor)
#define XDeleteProperty (::miyov::dyn::x11.XDeleteProperty)
#define XDestroyIC (::miyov::dyn::x11.XDestroyIC)
#define XDestroyWindow (::miyov::dyn::x11.XDestroyWindow)
#define XEventsQueued (::miyov::dyn::x11.XEventsQueued)
#define XFilterEvent (::miyov::dyn::x11.XFilterEvent)
#define XFlush (::miyov::dyn::x11.XFlush)
#define XFree (::miyov::dyn::x11.XFree)
#define XFreeColormap (::miyov::dyn::x11.XFreeColormap)
#define XFreeCursor (::miyov::dyn::x11.XFreeCursor)
#define XFreeGC (::miyov::dyn::x11.XFreeGC)
#define XFreePixmap (::miyov::dyn::x11.XFreePixmap)
#define XGetAtomName (::miyov::dyn::x11.XGetAtomName)
#define XGetICValues (::miyov::dyn::x11.XGetICValues)
#define XGetIMValues (::miyov::dyn::x11.XGetIMValues)
#define XGetSelectionOwner (::miyov::dyn::x11.XGetSelectionOwner)
#define XGetWindowAttributes (::miyov::dyn::x11.XGetWindowAttributes)
#define XGetWindowProperty (::miyov::dyn::x11.XGetWindowProperty)
#define XGrabKeyboard (::miyov::dyn::x11.XGrabKeyboard)
#define XGrabPointer (::miyov::dyn::x11.XGrabPointer)
#define XGrabServer (::miyov::dyn::x11.XGrabServer)
#define XIconifyWindow (::miyov::dyn::x11.XIconifyWindow)
#define XInternAtom (::miyov::dyn::x11.XInternAtom)
#define XInternAtoms (::miyov::dyn::x11.XInternAtoms)
#define XLocaleOfIM (::miyov::dyn::x11.XLocaleOfIM)
#define XLookupString (::miyov::dyn::x11.XLookupString)
#define XMapRaised (::miyov::dyn::x11.XMapRaised)
#define XMapWindow (::miyov::dyn::x11.XMapWindow)
#define XMatchVisualInfo (::miyov::dyn::x11.XMatchVisualInfo)
#define XMoveResizeWindow (::miyov::dyn::x11.XMoveResizeWindow)
#define XNextEvent (::miyov::dyn::x11.XNextEvent)
#define XOpenDisplay (::miyov::dyn::x11.XOpenDisplay)
#define XOpenIM (::miyov::dyn::x11.XOpenIM)
#define XPending (::miyov::dyn::x11.XPending)
#define XPutImage (::miyov::dyn::x11.XPutImage)
#define XQueryPointer (::miyov::dyn::x11.XQueryPointer)
#define XRegisterIMInstantiateCallback (::miyov::dyn::x11.XRegisterIMInstantiateCallback)
#define XResizeWindow (::miyov::dyn::x11.XResizeWindow)
#define XSelectInput (::miyov::dyn::x11.XSelectInput)
#define XSendEvent (::miyov::dyn::x11.XSendEvent)
#define XSetClassHint (::miyov::dyn::x11.XSetClassHint)
#define XSetErrorHandler (::miyov::dyn::x11.XSetErrorHandler)
#define XSetICFocus (::miyov::dyn::x11.XSetICFocus)
#define XSetICValues (::miyov::dyn::x11.XSetICValues)
#define XSetIMValues (::miyov::dyn::x11.XSetIMValues)
#define XSetInputFocus (::miyov::dyn::x11.XSetInputFocus)
#define XSetLocaleModifiers (::miyov::dyn::x11.XSetLocaleModifiers)
#define XSetSelectionOwner (::miyov::dyn::x11.XSetSelectionOwner)
#define XSetTransientForHint (::miyov::dyn::x11.XSetTransientForHint)
#define XSetWMNormalHints (::miyov::dyn::x11.XSetWMNormalHints)
#define XSetWMProtocols (::miyov::dyn::x11.XSetWMProtocols)
#define XStoreName (::miyov::dyn::x11.XStoreName)
#define XSupportsLocale (::miyov::dyn::x11.XSupportsLocale)
#define XTranslateCoordinates (::miyov::dyn::x11.XTranslateCoordinates)
#define XUngrabKeyboard (::miyov::dyn::x11.XUngrabKeyboard)
#define XUngrabPointer (::miyov::dyn::x11.XUngrabPointer)
#define XUngrabServer (::miyov::dyn::x11.XUngrabServer)
#define XUnregisterIMInstantiateCallback (::miyov::dyn::x11.XUnregisterIMInstantiateCallback)
#define XUnsetICFocus (::miyov::dyn::x11.XUnsetICFocus)
#define XVaCreateNestedList (::miyov::dyn::x11.XVaCreateNestedList)
#define XkbKeycodeToKeysym (::miyov::dyn::x11.XkbKeycodeToKeysym)
#define XkbSetDetectableAutoRepeat (::miyov::dyn::x11.XkbSetDetectableAutoRepeat)
#define XmbResetIC (::miyov::dyn::x11.XmbResetIC)
#define Xutf8LookupString (::miyov::dyn::x11.Xutf8LookupString)

#endif // MIYOV_COMMON_LINUX_X11_DYN_HPP
