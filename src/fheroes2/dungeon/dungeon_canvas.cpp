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

#include "dungeon_canvas.h"

#include <algorithm>
#include <cassert>
#include <cstring>
#include <vector>

#include "localevent.h"
#include "screen.h"

namespace
{
    // The canvas is never lower than this number of pixels, except for very small resolutions.
    constexpr int32_t minCanvasHeight{ 440 };

    fheroes2::Image canvas;
    int32_t canvasScale{ 1 };

    // The content of the canvas right after grabScreen().
    std::vector<uint8_t> grabbedPixels;
}

fheroes2::Image & Dungeon::getCanvas()
{
    return canvas;
}

int32_t Dungeon::getCanvasScale()
{
    return canvasScale;
}

void Dungeon::resetCanvas()
{
    const fheroes2::Display & display = fheroes2::Display::instance();

    canvasScale = std::clamp( std::min( display.height() / minCanvasHeight, display.width() / 640 ), 1, 6 );

    canvas._disableTransformLayer();
    canvas.resize( ( display.width() + canvasScale - 1 ) / canvasScale, ( display.height() + canvasScale - 1 ) / canvasScale );
    canvas.fill( 0 );
}

void Dungeon::showCanvas()
{
    fheroes2::Display & display = fheroes2::Display::instance();

    const int32_t width = display.width();
    const int32_t height = display.height();
    assert( canvas.width() * canvasScale >= width && canvas.height() * canvasScale >= height );

    const uint8_t * in = canvas.image();
    uint8_t * out = display.image();

    for ( int32_t y = 0; y < height; ++y ) {
        uint8_t * line = out + static_cast<ptrdiff_t>( y ) * width;

        if ( y % canvasScale != 0 ) {
            std::memcpy( line, line - width, static_cast<size_t>( width ) );
            continue;
        }

        const uint8_t * source = in + static_cast<ptrdiff_t>( y / canvasScale ) * canvas.width();
        if ( canvasScale == 1 ) {
            std::memcpy( line, source, static_cast<size_t>( width ) );
            continue;
        }

        for ( int32_t x = 0; x < width; ++source ) {
            for ( int32_t i = 0; i < canvasScale && x < width; ++i, ++x ) {
                line[x] = *source;
            }
        }
    }

    display.render();
}

void Dungeon::grabScreen()
{
    const fheroes2::Display & display = fheroes2::Display::instance();

    const int32_t width = canvas.width();
    const int32_t height = canvas.height();
    // The last line and the last column can be incomplete.
    const int32_t center = canvasScale / 2;

    uint8_t * out = canvas.image();

    for ( int32_t y = 0; y < height; ++y ) {
        const uint8_t * line = display.image() + static_cast<ptrdiff_t>( std::min( y * canvasScale + center, display.height() - 1 ) ) * display.width();

        for ( int32_t x = 0; x < width; ++x, ++out ) {
            *out = line[std::min( x * canvasScale + center, display.width() - 1 )];
        }
    }

    grabbedPixels.assign( canvas.image(), canvas.image() + static_cast<ptrdiff_t>( width ) * height );
}

void Dungeon::mergeCanvas()
{
    fheroes2::Display & display = fheroes2::Display::instance();

    const int32_t width = canvas.width();
    const int32_t height = canvas.height();
    assert( grabbedPixels.size() == static_cast<size_t>( width ) * height );

    const uint8_t * in = canvas.image();
    const uint8_t * grabbed = grabbedPixels.data();

    for ( int32_t y = 0; y < height; ++y, in += width, grabbed += width ) {
        if ( std::memcmp( in, grabbed, static_cast<size_t>( width ) ) == 0 ) {
            continue;
        }

        const int32_t top = y * canvasScale;
        const int32_t bottom = std::min( top + canvasScale, display.height() );

        for ( int32_t x = 0; x < width; ++x ) {
            if ( in[x] == grabbed[x] ) {
                continue;
            }

            const int32_t left = x * canvasScale;
            const int32_t right = std::min( left + canvasScale, display.width() );

            for ( int32_t line = top; line < bottom; ++line ) {
                std::memset( display.image() + static_cast<ptrdiff_t>( line ) * display.width() + left, in[x], static_cast<size_t>( std::max( 0, right - left ) ) );
            }
        }
    }

    display.render();
}

fheroes2::Point Dungeon::getCanvasCursor()
{
    const fheroes2::Point & cursor = LocalEvent::Get().getMouseCursorPos();
    return { cursor.x / canvasScale, cursor.y / canvasScale };
}
