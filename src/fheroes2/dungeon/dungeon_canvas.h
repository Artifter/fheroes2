/***************************************************************************
 *   fheroes2: https://github.com/ihhub/fheroes2                           *
 *   Copyright (C) 2026                                                    *
 *                                                                         *
 *   This program is free software; you can redistribute it and/or modify  *
 *   it under the terms of the GNU General Public License as published by  *
 *   the Free Software Foundation; either version 2 of the License, or     *
 *   (at your option) any later version.                                   *
 *                                                                         *
 *   This program is distributed in the hope that it will be useful,       *
 *   but WITHOUT ANY WARRANTY; without even the implied warranty of        *
 *   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the         *
 *   GNU General Public License for more details.                          *
 *                                                                         *
 *   You should have received a copy of the GNU General Public License     *
 *   along with this program; if not, write to the                         *
 *   Free Software Foundation, Inc.,                                       *
 *   59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.             *
 ***************************************************************************/

#pragma once

#include <cstdint>

#include "image.h"
#include "math_base.h"
#include "screen.h"

namespace Dungeon
{
    // Chooses the resolution for the dungeon in the same way as The Binding of Isaac does it: the game is drawn in the real resolution of the window (or of the
    // whole screen in the full screen mode), and the art is enlarged by the biggest whole number which still shows enough of the floor around the hero. So the
    // visible part of the floor is almost the same on every screen, pixels stay sharp and everything can move by less than one pixel of the art.
    //
    // The previous resolution is restored when this object is destroyed.
    class ScreenMode
    {
    public:
        ScreenMode();
        ~ScreenMode();

        ScreenMode( const ScreenMode & ) = delete;
        ScreenMode & operator=( const ScreenMode & ) = delete;

    private:
        fheroes2::ResolutionInfo _previous;
    };

    // All menus and panels are drawn on a separate image which is shown with big pixels on big screens. The floor is drawn directly on the screen, because it has
    // to move smoothly: see View.
    // This is a single layer image: there is nothing transparent on it.
    fheroes2::Image & getCanvas();

    // How many times every pixel of the canvas is enlarged on the screen: 1, 2, 3...
    int32_t getCanvasScale();

    // Creates the canvas for the current resolution. It must be called when the game mode starts.
    void resetCanvas();

    // Shows the canvas on the screen.
    void showCanvas();

    // Copies the current content of the screen to the canvas. Everything that is drawn on the canvas after this call is shown above the screen by mergeCanvas().
    void grabScreen();

    // Shows only those pixels of the canvas which were changed after grabScreen().
    void mergeCanvas();

    // The position of the mouse cursor on the canvas.
    fheroes2::Point getCanvasCursor();
}
