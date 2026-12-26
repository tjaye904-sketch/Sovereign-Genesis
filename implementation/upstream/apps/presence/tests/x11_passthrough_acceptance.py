#!/usr/bin/env python3
"""Interactive X11/XWayland acceptance test for Presence mouse input shaping.

Creates a temporary 16x16 override-redirect marker beneath the Presence
window and checks ShapeInput routing without obscuring the desktop. The default mode uses XTest synthetic
input. Pass --manual to display a small green target through a transparent
pixel and verify real pointer/click routing under a Wayland compositor.
"""

from __future__ import annotations

import ctypes
import os
import sys
import time
from ctypes import POINTER, byref, c_char_p, c_int, c_long, c_short, c_ubyte
from ctypes import c_uint, c_ulong, c_ushort, c_void_p, create_string_buffer


class XRectangle(ctypes.Structure):
    _fields_ = [
        ("x", c_short),
        ("y", c_short),
        ("width", c_ushort),
        ("height", c_ushort),
    ]


class XWindowChanges(ctypes.Structure):
    _fields_ = [
        ("x", c_int),
        ("y", c_int),
        ("width", c_int),
        ("height", c_int),
        ("border_width", c_int),
        ("sibling", c_ulong),
        ("stack_mode", c_int),
    ]


class XWindowAttributes(ctypes.Structure):
    _fields_ = [
        ("x", c_int), ("y", c_int), ("width", c_int), ("height", c_int),
        ("border_width", c_int), ("depth", c_int), ("visual", c_void_p),
        ("root", c_ulong), ("window_class", c_int), ("bit_gravity", c_int),
        ("win_gravity", c_int), ("backing_store", c_int),
        ("backing_planes", c_ulong), ("backing_pixel", c_ulong),
        ("save_under", c_int), ("colormap", c_ulong),
        ("map_installed", c_int), ("map_state", c_int),
        ("all_event_masks", c_long), ("your_event_mask", c_long),
        ("do_not_propagate_mask", c_long), ("override_redirect", c_int),
        ("screen", c_void_p),
    ]


class XSetWindowAttributes(ctypes.Structure):
    _fields_ = [
        ("background_pixmap", c_ulong),
        ("background_pixel", c_ulong),
        ("border_pixmap", c_ulong),
        ("border_pixel", c_ulong),
        ("bit_gravity", c_int),
        ("win_gravity", c_int),
        ("backing_store", c_int),
        ("backing_planes", c_ulong),
        ("backing_pixel", c_ulong),
        ("save_under", c_int),
        ("event_mask", c_long),
        ("do_not_propagate_mask", c_long),
        ("override_redirect", c_int),
        ("colormap", c_ulong),
        ("cursor", c_ulong),
    ]


def load_library(env_name: str, soname: str):
    return ctypes.CDLL(os.environ.get(env_name, soname))


def configure_x11(x11, xext, xtst) -> None:
    x11.XOpenDisplay.argtypes = [c_char_p]
    x11.XOpenDisplay.restype = c_void_p
    x11.XCloseDisplay.argtypes = [c_void_p]
    x11.XDefaultRootWindow.argtypes = [c_void_p]
    x11.XDefaultRootWindow.restype = c_ulong
    x11.XQueryTree.argtypes = [
        c_void_p, c_ulong, POINTER(c_ulong), POINTER(c_ulong),
        POINTER(POINTER(c_ulong)), POINTER(c_uint),
    ]
    x11.XQueryTree.restype = c_int
    x11.XFetchName.argtypes = [c_void_p, c_ulong, POINTER(c_char_p)]
    x11.XFetchName.restype = c_int
    x11.XGetGeometry.argtypes = [
        c_void_p, c_ulong, POINTER(c_ulong), POINTER(c_int), POINTER(c_int),
        POINTER(c_uint), POINTER(c_uint), POINTER(c_uint), POINTER(c_uint),
    ]
    x11.XGetGeometry.restype = c_int
    x11.XGetWindowAttributes.argtypes = [c_void_p, c_ulong, POINTER(XWindowAttributes)]
    x11.XGetWindowAttributes.restype = c_int
    x11.XTranslateCoordinates.argtypes = [
        c_void_p, c_ulong, c_ulong, c_int, c_int,
        POINTER(c_int), POINTER(c_int), POINTER(c_ulong),
    ]
    x11.XTranslateCoordinates.restype = c_int
    x11.XCreateWindow.argtypes = [
        c_void_p, c_ulong, c_int, c_int, c_uint, c_uint, c_uint,
        c_int, c_uint, c_void_p, c_ulong, POINTER(XSetWindowAttributes),
    ]
    x11.XCreateWindow.restype = c_ulong
    x11.XSelectInput.argtypes = [c_void_p, c_ulong, c_long]
    x11.XMapWindow.argtypes = [c_void_p, c_ulong]
    x11.XConfigureWindow.argtypes = [
        c_void_p, c_ulong, c_uint, POINTER(XWindowChanges),
    ]
    x11.XConfigureWindow.restype = c_int
    x11.XDestroyWindow.argtypes = [c_void_p, c_ulong]
    x11.XSync.argtypes = [c_void_p, c_int]
    x11.XFree.argtypes = [c_void_p]
    x11.XQueryPointer.argtypes = [
        c_void_p, c_ulong, POINTER(c_ulong), POINTER(c_ulong),
        POINTER(c_int), POINTER(c_int), POINTER(c_int), POINTER(c_int),
        POINTER(c_uint),
    ]
    x11.XQueryPointer.restype = c_int
    x11.XCheckWindowEvent.argtypes = [c_void_p, c_ulong, c_long, c_void_p]
    x11.XCheckWindowEvent.restype = c_int

    xext.XShapeQueryExtension.argtypes = [
        c_void_p, POINTER(c_int), POINTER(c_int),
    ]
    xext.XShapeQueryExtension.restype = c_int
    xext.XShapeQueryVersion.argtypes = [
        c_void_p, POINTER(c_int), POINTER(c_int),
    ]
    xext.XShapeQueryVersion.restype = c_int
    xext.XShapeGetRectangles.argtypes = [
        c_void_p, c_ulong, c_int, POINTER(c_int), POINTER(c_int),
    ]
    xext.XShapeGetRectangles.restype = POINTER(XRectangle)

    if xtst is not None:
        xtst.XTestQueryExtension.argtypes = [
            c_void_p, POINTER(c_int), POINTER(c_int), POINTER(c_int), POINTER(c_int),
        ]
        xtst.XTestQueryExtension.restype = c_int
        xtst.XTestFakeMotionEvent.argtypes = [
            c_void_p, c_int, c_int, c_int, c_ulong,
        ]
        xtst.XTestFakeMotionEvent.restype = c_int
        xtst.XTestFakeButtonEvent.argtypes = [
            c_void_p, c_uint, c_int, c_ulong,
        ]
        xtst.XTestFakeButtonEvent.restype = c_int


def find_presence_window(x11, display, root) -> tuple[int, str]:
    root_return = c_ulong()
    parent_return = c_ulong()
    children = POINTER(c_ulong)()
    child_count = c_uint()
    if not x11.XQueryTree(
        display, root, byref(root_return), byref(parent_return),
        byref(children), byref(child_count),
    ):
        raise RuntimeError("XQueryTree failed for root window")

    found = 0
    found_name = ""
    try:
        for index in range(child_count.value):
            name = c_char_p()
            child = children[index]
            if x11.XFetchName(display, child, byref(name)) and name.value:
                title = name.value.decode("utf-8", errors="replace")
                x11.XFree(name)
                if title.startswith("Sovereign Presence"):
                    found = int(child)
                    found_name = title
                    break
    finally:
        if children:
            x11.XFree(children)

    if not found:
        raise RuntimeError("Could not find the live Sovereign Presence X11 window")
    return found, found_name


def point_in_rectangles(rectangles, x: int, y: int) -> bool:
    return any(
        rect.x <= x < rect.x + rect.width
        and rect.y <= y < rect.y + rect.height
        for rect in rectangles
    )


def choose_points(rectangles, width: int, height: int) -> tuple[tuple[int, int], tuple[int, int]]:
    opaque = None
    for rect in sorted(rectangles, key=lambda item: item.width * item.height, reverse=True):
        if rect.width and rect.height:
            opaque = (rect.x + rect.width // 2, rect.y + rect.height // 2)
            break
    if opaque is None:
        raise RuntimeError("XShape input region contains no opaque rectangles")

    transparent = None
    # Prefer the outer edges, then scan the viewport for a point outside ShapeInput.
    candidates = [
        (2, 2), (width - 3, 2), (2, height - 3),
        (width - 3, height - 3), (width // 2, 2),
        (width // 2, height - 3), (2, height // 2),
        (width - 3, height // 2),
    ]
    candidates.extend(
        (x, y)
        for y in range(2, height - 2, max(1, height // 48))
        for x in range(2, width - 2, max(1, width // 48))
    )
    for point in candidates:
        if 0 <= point[0] < width and 0 <= point[1] < height:
            if not point_in_rectangles(rectangles, *point):
                transparent = point
                break
    if transparent is None:
        raise RuntimeError("The input region covers the entire Presence window")
    if transparent == opaque:
        raise RuntimeError("Could not select distinct opaque and transparent test points")
    return opaque, transparent


def query_pointer(x11, display, root) -> tuple[int, int, int]:
    root_return = c_ulong()
    child_return = c_ulong()
    root_x = c_int()
    root_y = c_int()
    win_x = c_int()
    win_y = c_int()
    mask = c_uint()
    if not x11.XQueryPointer(
        display, root, byref(root_return), byref(child_return),
        byref(root_x), byref(root_y), byref(win_x), byref(win_y), byref(mask),
    ):
        raise RuntimeError("XQueryPointer failed")
    return int(child_return.value), root_x.value, root_y.value


def main() -> int:
    manual = "--manual" in sys.argv[1:]
    if "--help" in sys.argv[1:] or "-h" in sys.argv[1:]:
        print("Usage: x11_passthrough_acceptance.py [--manual]")
        print("Default: synthetic XTest pointer/click probe.")
        print("--manual: wait for a physical click on a green marker through a transparent pixel, then verify opaque avatar routing.")
        return 0
    x11 = load_library("SOVEREIGN_LIBX11", "libX11.so.6")
    xext = load_library("SOVEREIGN_LIBXEXT", "libXext.so.6")
    xtst = None if manual else load_library("SOVEREIGN_LIBXTST", "libXtst.so.6")
    configure_x11(x11, xext, xtst)

    display = x11.XOpenDisplay(None)
    if not display:
        raise RuntimeError("XOpenDisplay failed; check DISPLAY and XAUTHORITY")
    target = 0
    rectangles_ptr = None
    try:
        root = x11.XDefaultRootWindow(display)
        overlay, title = find_presence_window(x11, display, root)

        shape_event = c_int()
        shape_error = c_int()
        if not xext.XShapeQueryExtension(display, byref(shape_event), byref(shape_error)):
            raise RuntimeError("XShape extension is unavailable")
        shape_major = c_int()
        shape_minor = c_int()
        if not xext.XShapeQueryVersion(display, byref(shape_major), byref(shape_minor)):
            raise RuntimeError("XShape version query failed")

        if not manual:
            xtest_event = c_int()
            xtest_error = c_int()
            xtest_major = c_int()
            xtest_minor = c_int()
            if not xtst.XTestQueryExtension(
                display, byref(xtest_event), byref(xtest_error),
                byref(xtest_major), byref(xtest_minor),
            ):
                raise RuntimeError("XTest extension is unavailable")

        parent = c_ulong()
        x = c_int()
        y = c_int()
        width = c_uint()
        height = c_uint()
        border = c_uint()
        depth = c_uint()
        if not x11.XGetGeometry(
            display, overlay, byref(parent), byref(x), byref(y),
            byref(width), byref(height), byref(border), byref(depth),
        ):
            raise RuntimeError("XGetGeometry failed for Presence")
        root_x = c_int()
        root_y = c_int()
        child = c_ulong()
        if not x11.XTranslateCoordinates(
            display, overlay, root, 0, 0,
            byref(root_x), byref(root_y), byref(child),
        ):
            raise RuntimeError("Could not translate Presence window coordinates")

        count = c_int()
        ordering = c_int()
        rectangles_ptr = xext.XShapeGetRectangles(
            display, overlay, 2, byref(count), byref(ordering)  # ShapeInput
        )
        if not rectangles_ptr or count.value < 2:
            raise RuntimeError(
                f"Expected a non-rectangular ShapeInput region; got {count.value} rectangles"
            )
        rectangles = [rectangles_ptr[i] for i in range(count.value)]
        opaque, transparent = choose_points(rectangles, width.value, height.value)

        # Use a small marker only. A full-size InputOutput window with its
        # default black background masks the desktop through every transparent
        # Presence pixel, making a valid overlay appear to black out the screen.
        marker_attrs = XSetWindowAttributes()
        marker_attrs.override_redirect = 1
        marker_attrs.background_pixel = 0x00FF00
        target = x11.XCreateWindow(
            display, parent.value,
            x.value + transparent[0], y.value + transparent[1],
            16, 16, 0, 0, 1, None,
            (1 << 1) | (1 << 9), byref(marker_attrs),
            # CWBackPixel | CWOverrideRedirect; CopyFromParent, InputOutput.
        )
        if not target:
            raise RuntimeError("Could not create the temporary transparent-pixel marker")
        x11.XSelectInput(display, target, 1 << 2)  # ButtonPressMask
        x11.XMapWindow(display, target)
        stack = XWindowChanges()
        stack.sibling = overlay
        stack.stack_mode = 1  # Below
        x11.XConfigureWindow(display, target, (1 << 5) | (1 << 6), byref(stack))
        x11.XSync(display, 0)
        time.sleep(0.1)

        target_parent = c_ulong()
        tx = c_int()
        ty = c_int()
        tw = c_uint()
        th = c_uint()
        tb = c_uint()
        td = c_uint()
        x11.XGetGeometry(
            display, target, byref(target_parent), byref(tx), byref(ty),
            byref(tw), byref(th), byref(tb), byref(td),
        )
        overlay_attrs = XWindowAttributes()
        target_attrs = XWindowAttributes()
        x11.XGetWindowAttributes(display, overlay, byref(overlay_attrs))
        x11.XGetWindowAttributes(display, target, byref(target_attrs))
        sibling_root = c_ulong()
        sibling_parent = c_ulong()
        siblings = POINTER(c_ulong)()
        sibling_count = c_uint()
        x11.XQueryTree(
            display, parent.value, byref(sibling_root), byref(sibling_parent),
            byref(siblings), byref(sibling_count),
        )
        try:
            sibling_order = [hex(siblings[i]) for i in range(sibling_count.value)]
        finally:
            if siblings:
                x11.XFree(siblings)
        print(
            f"DEBUG: parent=0x{parent.value:x} root=0x{root:x} "
            f"Presence geometry root=({root_x.value},{root_y.value}) local=({x.value},{y.value}) "
            f"size={width.value}x{height.value}; marker=0x{target:x} "
            f"parent=0x{target_parent.value:x} local=({tx.value},{ty.value}) "
            f"size={tw.value}x{th.value}; marker_map_state={target_attrs.map_state}; "
            f"overlay_map_state={overlay_attrs.map_state}; siblings={sibling_order}; "
            f"ShapeInput rectangles={count.value}; opaque={opaque}; transparent={transparent}"
        )

        if manual:
            x11.XSync(display, 0)
            click_root = (root_x.value + transparent[0] + 8,
                          root_y.value + transparent[1] + 8)
            print(
                "MANUAL: click the small green square visible through the "
                f"transparent Presence area at screen coordinates {click_root}. "
                "The script waits up to 180 seconds.",
                flush=True,
            )
            event = create_string_buffer(192)
            deadline = time.monotonic() + 180
            while time.monotonic() < deadline:
                if x11.XCheckWindowEvent(display, target, 1 << 2, event):
                    break
                time.sleep(0.05)
            else:
                raise RuntimeError("No physical click reached the transparent marker")
            print("PASS: physical click reached the underlying marker through transparent pixels", flush=True)
            input(
                "Move the pointer over the avatar's visible body without clicking, "
                "then press Enter in this terminal: "
            )
            opaque_child, actual_x, actual_y = query_pointer(x11, display, parent.value)
            if opaque_child != overlay:
                raise RuntimeError(
                    f"Opaque avatar point at ({actual_x},{actual_y}) routed to "
                    f"0x{opaque_child:x}, expected Presence 0x{overlay:x}"
                )
            print(
                "PASS: physical pointer over the opaque avatar region is owned by "
                f"Presence at ({actual_x},{actual_y})",
                flush=True,
            )
            return 0

        # Opaque point: pointer ownership must remain with the Presence window.
        opaque_root = (root_x.value + opaque[0], root_y.value + opaque[1])
        if not xtst.XTestFakeMotionEvent(display, 0, *opaque_root, 0):
            raise RuntimeError("XTest could not move the pointer to the opaque test point")
        x11.XSync(display, 0)
        time.sleep(0.05)
        opaque_child, actual_x, actual_y = query_pointer(x11, display, parent.value)
        print(f"DEBUG: opaque pointer=({actual_x},{actual_y}) child=0x{opaque_child:x}")
        if opaque_child != overlay:
            raise RuntimeError(
                f"Opaque point {opaque} routed to 0x{opaque_child:x}, expected Presence 0x{overlay:x}"
            )

        # Transparent point: a synthetic click must reach the small marker below.
        transparent_root = (
            root_x.value + transparent[0],
            root_y.value + transparent[1],
        )
        if not xtst.XTestFakeMotionEvent(display, 0, *transparent_root, 0):
            raise RuntimeError("XTest could not move the pointer to the transparent test point")
        x11.XSync(display, 0)
        time.sleep(0.05)
        transparent_child, actual_x, actual_y = query_pointer(x11, display, parent.value)
        print(f"DEBUG: transparent pointer=({actual_x},{actual_y}) child=0x{transparent_child:x}")
        if (actual_x, actual_y) != transparent_root:
            raise RuntimeError(f"Pointer did not reach transparent test point {transparent_root}")
        if transparent_child != target:
            raise RuntimeError(
                f"Transparent point {transparent} routed to 0x{transparent_child:x}, "
                f"expected underlying target 0x{target:x}"
            )

        event = create_string_buffer(192)
        x11.XCheckWindowEvent(display, target, 1 << 2, event)
        if not xtst.XTestFakeButtonEvent(display, 1, 1, 0):
            raise RuntimeError("XTest could not synthesize the transparent-pixel button press")
        if not xtst.XTestFakeButtonEvent(display, 1, 0, 0):
            raise RuntimeError("XTest could not synthesize the transparent-pixel button release")
        x11.XSync(display, 0)
        time.sleep(0.05)
        if not x11.XCheckWindowEvent(display, target, 1 << 2, event):
            raise RuntimeError("Underlying target did not receive the click through transparent pixels")

        print(
            "PASS: XWayland ShapeInput pixel routing; "
            f"XShape={shape_major.value}.{shape_minor.value}; "
            f"rectangles={count.value}; window=0x{overlay:x} ({title}); "
            f"opaque={opaque}->Presence; transparent={transparent}->target; "
            "synthetic click reached target"
        )
        return 0
    finally:
        if target:
            x11.XDestroyWindow(display, target)
            x11.XSync(display, 0)
        if rectangles_ptr:
            x11.XFree(rectangles_ptr)
        x11.XCloseDisplay(display)


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"FAIL: {exc}", file=sys.stderr)
        raise SystemExit(1)
