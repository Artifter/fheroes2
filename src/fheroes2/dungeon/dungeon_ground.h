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

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

#include "dungeon_world.h"
#include "math_base.h"

// Materials of floors and walls. Unlike creatures they are made in the real resolution of the screen: all functions work with coordinates of the art, but they are
// calculated for every pixel of the screen.

namespace Dungeon
{
    // ---------------------------------------------------------------- Colors

    struct Rgb
    {
        float r{ 0 };
        float g{ 0 };
        float b{ 0 };

        Rgb operator+( const Rgb & other ) const
        {
            return { r + other.r, g + other.g, b + other.b };
        }

        Rgb operator*( const float value ) const
        {
            return { r * value, g * value, b * value };
        }
    };

    inline Rgb mix( const Rgb & first, const Rgb & second, const float value )
    {
        return first * ( 1.0F - value ) + second * value;
    }

    // Three colors for dark, usual and bright parts of a material.
    struct Ramp
    {
        Rgb dark;
        Rgb middle;
        Rgb bright;

        Rgb get( const float value ) const
        {
            return value < 0.5F ? mix( dark, middle, std::max( value, 0.0F ) * 2 ) : mix( middle, bright, std::min( value, 1.2F ) * 2 - 1 );
        }
    };

    // ---------------------------------------------------------------- Random values

    inline uint32_t getHash( const int32_t x, const int32_t y, const int32_t seed )
    {
        uint32_t value = static_cast<uint32_t>( x ) * 0x9E3779B1U + static_cast<uint32_t>( y ) * 0x85EBCA77U + static_cast<uint32_t>( seed ) * 0xC2B2AE3DU;
        value ^= value >> 15U;
        value *= 0x2C1B3C6DU;
        value ^= value >> 12U;
        value *= 0x297A2D39U;
        value ^= value >> 15U;
        return value;
    }

    // 0 .. 1
    inline float getNoise( const int32_t x, const int32_t y, const int32_t seed )
    {
        return static_cast<float>( getHash( x, y, seed ) & 0xFFFFU ) / 65535.0F;
    }

    // Smooth noise which is repeated after 'period' cells.
    float getSmoothNoise( const float x, const float y, const int32_t period, const int32_t seed );

    // ---------------------------------------------------------------- Looks

    // Every floor of the dungeon has its own materials, light, water and fog.
    struct GroundLook
    {
        Ramp floor;
        // Moss, roots, heat or gold.
        Ramp floorSecond;
        Ramp wall;
        Ramp wallSecond;
        Ramp top;
        Ramp water;
        // Its own weak light: orange light would make cold water look like mud.
        float waterGlow{ 0.10F };
        // The color of glowing parts.
        Rgb glow;
        // The bottom of a chasm.
        Rgb abyss;
        // How much of this color is visible without any light: 0 .. 1.
        float abyssGlow{ 0 };

        // Light of places which are explored but are not visible now and of visible places without any light.
        Rgb explored;
        Rgb visible;
        // Light of the torch close to the flame, in the middle and at the end.
        Rgb torchNear;
        Rgb torchMiddle;
        Rgb torchFar;

        // The fog takes light of torches, but it also has a bit of its own light.
        Rgb fog;
        float fogDensity{ 0 };
        // The size of clouds in pixels of the art.
        float fogSize{ 100 };
        // Pixels per second.
        float fogSpeedX{ 0 };
        float fogSpeedY{ 0 };
        float fogGlow{ 0 };

        // Little things in the air: dust, spores or ash.
        Rgb mote;
        int32_t moteCount{ 0 };
        // Pixels per second, a negative value means up.
        float moteSpeed{ 0 };
        bool isMoteGlowing{ false };
    };

    inline constexpr int32_t groundLookCount{ 6 };

    // It is one of values from 0 to groundLookCount - 1.
    int32_t getGroundLookId( const int32_t depth );
    const GroundLook & getGroundLook( const int32_t lookId );

    // ---------------------------------------------------------------- Tiles

    // Colors are 0xLLRRGGBB where LL is the light of the pixel itself.
    // Shapes are 0xGGHHXXYY: the gloss, the height above the lowest place, slopes in horizontal and vertical directions (128 is flat).
    struct GroundPixels
    {
        int32_t width{ 0 };
        int32_t height{ 0 };
        std::vector<uint32_t> colors;
        std::vector<uint32_t> shapes;

        void resize( const int32_t newWidth, const int32_t newHeight )
        {
            width = newWidth;
            height = newHeight;
            colors.assign( static_cast<size_t>( width ) * static_cast<size_t>( height ), 0 );
            shapes.assign( colors.size(), 0x00008080U );
        }

        size_t getIndex( const int32_t x, const int32_t y ) const
        {
            return static_cast<size_t>( y ) * static_cast<size_t>( width ) + static_cast<size_t>( x );
        }
    };

    struct GroundTile
    {
        GroundPixels pixels;
        // The average light of glowing pixels, 1 is a lot.
        Rgb light;
        // It has pixels which are animated, see below.
        bool isAnimated{ false };
        // The number of the last frame where it was used.
        uint32_t lastFrame{ 0 };
    };

    // Special values of the gloss for animated pixels. The height of water is the distance to the bank multiplied by 8, the height of a chasm is how visible its wall is.
    inline constexpr uint32_t waterGloss{ 255 };
    inline constexpr uint32_t chasmGloss{ 254 };

    // Drops fall from the ceiling into every tile with water, sometimes more often and sometimes more rarely. The time is in seconds.
    struct Drip
    {
        // The place inside of the tile, in pixels of the art.
        float x{ 0 };
        float y{ 0 };
        // The time since the drop has touched the water. It is still falling if the value is negative.
        float time{ 0 };
        bool isActive{ false };
    };

    inline constexpr float dripFallTime{ 0.34F };

    Drip getDrip( const Pos & pos, const float seconds );

    class Ground
    {
    public:
        // 'scale' is the number of pixels of the screen for one pixel of the art.
        void setup( const int32_t lookId, const int32_t scale );

        const GroundLook & getLook() const
        {
            return getGroundLook( std::max( _lookId, 0 ) );
        }

        int32_t getLookId() const
        {
            return _lookId;
        }

        int32_t getScale() const
        {
            return _scale;
        }

        // Draws the tile without creatures, items and light. It can be called by several threads.
        void bake( const Pos & pos, const std::function<TileType( const Pos & )> & getType, GroundTile & tile ) const;

        // Changes one row of pixels of a tile which has water or a chasm. 'place' is the first pixel on the floor and 'camera' is the left top corner of the screen, both
        // are in pixels of the screen: the bottom of chasms is far away, so it moves slower than everything else.
        void animate( uint32_t * colors, uint32_t * shapes, const int32_t count, const fheroes2::Point & place, const fheroes2::Point & camera, const float seconds ) const;

        // Stones of walls.
        const GroundPixels & getFace() const
        {
            return _face;
        }

        // Waves of water: the height and two slopes, 8 bits for everyone (128 is zero): 0x00HHXXYY. It is repeated after waveSize pixels of the screen.
        static constexpr int32_t waveSize{ 512 };

        // Clouds of fog: 0 .. 1. The coordinates are in cells, clouds are repeated after cloudSize cells.
        static constexpr int32_t cloudSize{ 256 };

        float getCloud( const float x, const float y ) const;

    private:
        struct Neighbours;

        uint32_t _getTopPixel( const Neighbours & around, const float x, const float y, const int32_t globalX, const int32_t globalY, uint32_t & shape ) const;

        int32_t _lookId{ -1 };
        int32_t _scale{ 0 };
        GroundPixels _floor;
        GroundPixels _top;
        GroundPixels _face;
        GroundPixels _crackedFace;
        std::vector<uint32_t> _waves;
        std::vector<float> _clouds;
    };

    // ---------------------------------------------------------------- Threads

    // Calls the function for all numbers from 0 to 'count' - 1. Several threads do it at the same time. It returns when everything is done.
    void runParallel( const int32_t count, const std::function<void( const int32_t )> & task );
}
