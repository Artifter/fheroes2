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

#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>

namespace fheroes2
{
    class Sprite;
}

// Own pictures of creatures. They replace the original ones step by step: the numbers of frames and the place of the creature are the same, but there are more colors.
namespace Dungeon
{
    struct ArtFrame
    {
        // The left top corner relative to the place of the creature.
        int32_t x;
        int32_t y;
        int32_t width;
        int32_t height;
    };

    struct ArtSet
    {
        // 0xRRGGBB. The color 1 is the first one here, 0 means that the pixel is empty.
        const uint32_t * colors;
        size_t colorCount;
        const ArtFrame * frames;
        size_t frameCount;
        // Pixels of all frames one after another, compressed by zlib.
        const uint8_t * data;
        size_t dataSize;
        size_t pixelCount;
    };

    const ArtSet & getWolfArt();

    // The picture for the floor. If it is an own one then its pixels are not colors of the palette: use getArtColors().
    const fheroes2::Sprite & getCreatureImage( const int32_t icnId, const uint32_t frame );
    uint32_t getCreatureImageCount( const int32_t icnId );

    // Colors 0xFFRRGGBB of the given picture or nullptr if this is an original picture with colors of the palette.
    const std::array<uint32_t, 256> * getArtColors( const fheroes2::Sprite & sprite );

    // The same picture for menus: they have only colors of the palette.
    const fheroes2::Sprite & getCreatureMenuImage( const int32_t icnId, const uint32_t frame );
}
