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
#include <memory>
#include <vector>

#include "dungeon_world.h"
#include "math_base.h"

namespace fheroes2
{
    class Image;
}

namespace Dungeon
{
    // Draws the floor, creatures, light and all effects. It never changes the world.
    class View
    {
    public:
        explicit View( World & world );
        ~View();

        View( const View & ) = delete;
        View & operator=( const View & ) = delete;

        // Must be called after a new floor is created: forgets everything about the previous one.
        void onNewFloor();

        // Events of the last turn. The view plays them step by step.
        void addEvents( const std::vector<Event> & events );

        // Returns true while the player should wait before the next turn. It must be short: the game has to feel fast.
        bool isBusy() const;

        // Shows all remaining animations at once. It is called when the player is faster than the animation.
        void skip();

        // Draws the whole canvas. The time is in milliseconds since the last call.
        void draw( fheroes2::Image & canvas, const double deltaTime );

        // The center of the tile on the canvas.
        fheroes2::Point getTileCenter( const Pos & pos ) const;
        // The tile under the point of the canvas.
        Pos getTileAt( const fheroes2::Point & point ) const;

    private:
        struct Data;
        std::unique_ptr<Data> _data;
    };
}
