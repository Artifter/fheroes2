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

#include "dungeon_view.h"
#include "math_base.h"

// Parts of the interface which are drawn in true colors under the canvas: hearts, the torch, gauges and frames. All of them have dark outlines, golden edges and violet
// gems, like the magical torch. All coordinates are in pixels of the canvas.
namespace Dungeon
{
    class HudArt
    {
    public:
        // 'scale' is the number of pixels of the screen for one pixel of the canvas. 'size' is the number of pixels of the canvas for one pixel of the art.
        HudArt( Frame & frame, const int32_t scale, const int32_t size, const double time );

        struct Health
        {
            int32_t hp{ 0 };
            int32_t maxHp{ 1 };
            int32_t shield{ 0 };
            // Hearts which were lost a moment ago are still white.
            double shownHp{ 0 };
            bool isHurt{ false };
        };

        static constexpr int32_t heartsInRow{ 10 };

        // Every heart is 2 health. Returns the size of the area.
        fheroes2::Size drawHearts( const int32_t x, const int32_t y, const Health & health );

        enum class GaugeType : uint8_t
        {
            FIRE,
            BLOOD
        };

        // A glowing liquid in a golden tube. Values are 0 .. 1, the second one follows the first one slowly.
        void drawGauge( const fheroes2::Rect & area, const GaugeType type, const double value, const double shownValue, const bool isBlinking );

        // The same torch that flies after the hero. The position is the middle of its bottom.
        void drawTorch( const int32_t x, const int32_t y, const double fuel );

        void drawCoin( const int32_t x, const int32_t y, const bool isShining );
        void drawKey( const int32_t x, const int32_t y, const bool isShining );

        enum class FrameStyle : uint8_t
        {
            // It cannot be used now.
            IRON,
            GOLD,
            // It is ready: the gems shine.
            MAGIC
        };

        // A place for a picture. 'charge' is 0 .. 1: how much magic is collected.
        void drawSlot( const fheroes2::Rect & area, const FrameStyle style, const double charge );
        // Only the frame around something, with a dark glass inside.
        void drawFrame( const fheroes2::Rect & area, const FrameStyle style, const uint32_t glassAlpha );
        void drawKeyCap( const fheroes2::Rect & area );

        void drawBlock( const double x, const double y, const int32_t width, const int32_t height, const uint32_t color, const uint32_t alpha );

    private:
        // Pixels of the art.
        void _drawArt( const int32_t x, const int32_t y, const int32_t column, const int32_t row, const uint32_t color, const uint32_t alpha = 256 );

        Frame & _frame;
        int32_t _scale{ 1 };
        int32_t _size{ 1 };
        double _time{ 0 };
    };
}
