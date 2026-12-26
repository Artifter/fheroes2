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
#include <functional>

namespace Dungeon
{
    // Draws a block of pixels of the art: the place, the size, the color 0xRRGGBB and the opacity (0 .. 256).
    using BlockPainter = std::function<void( const double x, const double y, const int32_t width, const int32_t height, const uint32_t color, const uint32_t alpha )>;

    // The flame of a torch: a drop which bends and tears at the top. The coordinates are relative to the center of its bottom, 'y' goes up. The result is 0 .. 1.
    float getTorchHeat( const float x, const float y, const float height, const float time, const float phase );

    // Few clear steps look better on such a small area than a gradient.
    uint32_t getTorchColor( const float heat );

    // The magical torch: it flies after the hero and shows how much oil is left at the corner of the screen.
    struct TorchPicture
    {
        // The middle of its top.
        double x{ 0 };
        double y{ 0 };
        // How far every row is shifted aside.
        float lean{ 0 };
        // The flame is bent by the wind.
        float bend{ 0 };
        float flameHeight{ 20 };
        // In milliseconds.
        float time{ 0 };
        bool isBurning{ true };
    };

    void drawTorchPicture( const TorchPicture & torch, const BlockPainter & drawBlock );
}
