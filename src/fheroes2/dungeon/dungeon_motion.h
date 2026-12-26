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
#include <optional>

#include "dungeon_world.h"

namespace Dungeon
{
    // The free movement of the hero's body in pixels. The rules know only tiles: every time the center of the body goes into another tile the owner of this object has
    // to make a usual step in the world and to tell whether the world has agreed. There is nothing about rendering or input devices here.
    class HeroMotion
    {
    public:
        static constexpr float tileSize{ 48 };
        // The body is a circle.
        static constexpr float bodyRadius{ 13 };

        enum class Barrier : uint8_t
        {
            NONE,
            // The whole body stays outside. It slides along walls and around corners.
            WALL,
            // Somebody stands there. The body is pushed away softly because creatures move too.
            CREATURE,
            // Only the center must stay outside: dangerous and paid places.
            LINE
        };

        using BarrierAt = std::function<Barrier( const Pos & )>;

        // Stops the body in the given place of the given tile.
        void reset( const Pos & tile, const float x, const float y );

        // Every part is -1, 0 or 1. The speed of diagonal movement is the same.
        void setInput( const Pos & direction )
        {
            _input = direction;
        }

        // In pixels per millisecond.
        void setTopSpeed( const float speed )
        {
            _topSpeed = speed;
        }

        // The body slides a bit after the key is released. It does not slide into another tile if this is set: the player has not asked for one more turn.
        void setCareful( const bool isCareful )
        {
            _isCareful = isCareful;
        }

        // Moves the body until the time is over or until it gets into another tile. Returns the rest of the time.
        // It does nothing until accept() or refuse() is called for the new tile.
        double update( const double time, const BarrierAt & barrierAt );

        // The direction to the tile where the center has just come.
        const std::optional<Pos> & getCrossing() const
        {
            return _crossing;
        }

        // The body is in the new tile.
        void accept();
        // The body stays in the old tile and bounces off its border.
        void refuse();

        // A push which fades out within a moment.
        void bounce( const Pos & direction, const float speed );

        // Something does not let the body move there. This is only about directions that are asked by the input.
        const Pos & getTouch() const
        {
            return _touch;
        }

        const Pos & getTile() const
        {
            return _tile;
        }

        float getX() const
        {
            return _x;
        }

        float getY() const
        {
            return _y;
        }

        float getSpeedX() const
        {
            return _speedX;
        }

        float getSpeedY() const
        {
            return _speedY;
        }

    private:
        void _makeStep( const float time, const BarrierAt & barrierAt );
        void _pushOutOfWalls( const float time, const BarrierAt & barrierAt );
        Pos _findHelp( const BarrierAt & barrierAt ) const;
        bool _findCrossing();

        Pos _tile;
        float _x{ 0 };
        float _y{ 0 };
        float _speedX{ 0 };
        float _speedY{ 0 };

        Pos _input;
        float _topSpeed{ 0.32F };
        bool _isCareful{ false };

        Pos _touch;
        // The body touches the corner of a wall or a wall next to a passage.
        bool _isAtWall{ false };
        std::optional<Pos> _crossing;
    };
}
