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

#include "math_base.h"

namespace Dungeon
{
    struct Frame;

    // Pictures of the story. They are composed of the art of the game in true colors, with light and movement.
    enum class Scene : uint8_t
    {
        // A hole behind the castle, there is light in it.
        HOLE,
        // All floors of the dungeon from the top to the bottom.
        FLOORS,
        // The spell is put on soldiers.
        SPELL,
        // The warlock at his table. The dungeon is visible in the crystal ball.
        STUDY,

        // What is found on every floor.
        BURNT_RINGS,
        GRAVES,
        GOBLINS,
        LIST,
        FURNACE,
        DOOR,

        OPEN_DOOR,
        // The servant looks into another crystal ball.
        SAME_STUDY,
        // The golden ring under the warlock.
        LAST_RING,
        FACE,
        FACE_WITH_RING,
        // An empty chair, much later.
        CHAIR
    };

    class StoryPainter
    {
    public:
        // Monster::MonsterType of the servant and of the last beast.
        StoryPainter( const int32_t servantId, const int32_t beastId );
        ~StoryPainter();

        StoryPainter( const StoryPainter & ) = delete;
        StoryPainter & operator=( const StoryPainter & ) = delete;

        // Draws the picture into the given area of the frame. 'time' is in milliseconds since the scene has begun, the brightness is from 0 to 1.
        void draw( const Scene scene, Frame & frame, const fheroes2::Rect & area, const double time, const double deltaTime, const double brightness );

    private:
        struct Data;
        std::unique_ptr<Data> _data;
    };
}
