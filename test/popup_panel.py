#!/usr/bin/env python3
"""A panel's menu: a popup whose parent is a layer surface, placed against the screen.

`popup_panel` in dwl's suite is a menu over a *window* — the file's name is about
dunst, not about a panel, and the geometry it asserts is what `test/popup_submenu.py`
already draws. The case that had no equivalent here is the other half of the name:
a popup of a **layer surface**, which is what a bar's context menu is. The protocol
gives it through `zwlr_layer_surface_v1.get_popup`, wlroots keeps those popups in
the layer surface's own list, and the compositor has to place and draw them.

Both halves of that work are here. The popup is created in the panel's scene tree,
so it is drawn above the bar, and it is constrained against the output box moved
into the panel's coordinates — the same recomputation a window's menu gets, from
the positioner's rules, at the panel's current place.

The geometry is what makes the constraint visible: the panel is in the bottom-right
corner and the client asks for the menu *below* it, which is off the screen. A
compositor that passed the positioner's box through would leave it under the bottom
edge; the answer has to be the flipped one, above the bar. A window sits behind
both, so the capture also says the popup is above a window and not under it.

What it catches: a layer surface whose `new_popup` is not watched (no configure is
ever scheduled, and the menu is never drawn at all), a popup tree that is not in
the surface's own tree (drawn at the wrong origin), and a placement that skips the
constraint (the menu stays under the bottom edge and the probe above the bar is
wallpaper).
"""

import os
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", "..", "fx-test", "test"))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_X, WIN_Y, WIN_W, WIN_H = 100, 100, 300, 200
# The bar: bottom-right, 40 px off both edges, 200x40
PANEL_W, PANEL_H, MARGIN = 200, 40, 40
PANEL_X = WIDTH - MARGIN - PANEL_W
PANEL_Y = HEIGHT - MARGIN - PANEL_H
# Its menu: the panel's width, asked for below the bar, which is off the screen
MENU_W, MENU_H = 200, 120

BLUE = (0x00, 0x00, 0xff)
RED = (0xff, 0x00, 0x00)
GREEN = (0x00, 0xff, 0x00)
WINDOW = (0x20, 0x20, 0x20)
WALLPAPER = (0xff, 0xff, 0xff)

ESCAPE = 1


def main():
    directory = tempfile.mkdtemp()
    os.environ["NEW_WM_CONFIG"] = os.path.join(directory, "config")
    with open(os.environ["NEW_WM_CONFIG"], "w") as file:
        file.write("# the defaults: floating windows\n")

    with fx.Compositor(EXE, WIDTH, HEIGHT, args=["--test"]) as compositor:
        compositor.ok("set_wallpaper solid ffffff")
        # A window under both, so the capture says the menu is above one
        compositor.ok("spawn_client %s --size %dx%d --color %02x%02x%02x"
                      % ((CLIENT, WIN_W, WIN_H) + WINDOW))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))

        # The bar takes the keyboard as it maps, and paints green when a key
        # arrives: what a menu that is clicked and then typed into needs
        compositor.ok("spawn_client %s --layer-shell --layer top --anchor"
                      " bottom-right --margin %d --size %dx%d --color %02x%02x%02x"
                      " --keyboard-interactive exclusive --key-color %02x%02x%02x"
                      " --layer-popup --layer-popup-color %02x%02x%02x"
                      " --layer-popup-size %dx%d"
                      % ((CLIENT, MARGIN, PANEL_W, PANEL_H) + BLUE + GREEN + RED
                         + (MENU_W, MENU_H)))
        compositor.ok("wait_mapped 2")
        # The menu is an object of its own, and its configure is a roundtrip
        compositor.ok("wait_popups 1")
        compositor.ok("settle")
        frame = compositor.dump("-")

        # The pointer over the menu, which belongs to the bar
        reply = compositor.channel.line("pointer %d %d"
                                       % (PANEL_X + MENU_W // 2,
                                          PANEL_Y - MENU_H // 2))
        if reply.strip() != "OK pointer 0 surface 1 layer 2":
            raise fx.ScenarioError("the pointer over the menu: %r"
                                   % reply.strip())

        # A click on the menu, then a key: it is the bar that has the keyboard
        compositor.ok("pointer_press %d %d left"
                      % (PANEL_X + MENU_W // 2, PANEL_Y - MENU_H // 2))
        compositor.ok("pointer_release left")
        # `commit`: the bar's own repaint is the frame, and the wait is armed
        # before the key (a separate wait_committed is a race, see
        # cmd_signal_client's note)
        compositor.ok("key_send %d commit" % ESCAPE)
        compositor.ok("settle")
        typed = compositor.dump("-")

    # The bar where it was asked for, and its menu flipped above it: below the
    # bar there is nothing but the wallpaper, which is what the screen had room for
    check_pixel(frame, PANEL_X + PANEL_W // 2, PANEL_Y + PANEL_H // 2,
                "the bar in the corner", want=BLUE)
    check_pixel(frame, PANEL_X + MENU_W // 2, PANEL_Y - MENU_H // 2,
                "the menu above the bar", want=RED)
    check_pixel(frame, PANEL_X + MENU_W // 2, PANEL_Y + PANEL_H + 20,
                "where the menu asked to be", want=WALLPAPER)
    # ...and over the window, which is behind both
    check_pixel(frame, WIN_X + WIN_W // 2, WIN_Y + WIN_H // 2,
                "the window behind the bar and the menu", want=WINDOW)
    check_pixel(frame, WIDTH // 2, HEIGHT // 2, "the wallpaper", want=WALLPAPER)

    # The click landed on the menu and the key on the bar that owns it
    check_pixel(typed, PANEL_X + PANEL_W // 2, PANEL_Y + PANEL_H // 2,
                "the bar after the click and the key", want=GREEN)

    print("popup_panel: a panel's menu is placed, drawn and clicked as its own")


sys.exit(fx.run("popup_panel", main))
