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

#include "dungeon_world.h"

namespace Dungeon
{
    // The last floor of the dungeon.
    inline constexpr int32_t floorCount{ 6 };

    Theme getTheme( const int32_t depth );

    // Fills world.floor and places enemies and pickups. The number of the floor is in world.depth. Everything that is needed to finish the floor can be reached.
    void generateFloor( World & world );

    // Returns true if it is not possible to go around this tile, so nothing can be put there.
    bool isCrossing( const Floor & floor, const Pos & pos );

    // Places a group of enemies in the room, not too close to the hero.
    void spawnGroup( World & world, const Room & room, const int32_t budget );
}
