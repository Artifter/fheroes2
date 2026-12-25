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
#include <vector>

#include "map_format_info.h"

namespace Dungeon
{
    struct FloorConfig
    {
        uint32_t seed{ 0 };

        // Floors are counted from 1.
        int32_t floor{ 1 };
        bool isLastFloor{ false };

        int race{ 0 };

        // The strength of every guard, see Monster::GetMonsterStrength().
        double guardStrength{ 0 };
        double hunterStrength{ 0 };

        // Artifacts to be placed on the floor.
        int32_t firstArtifact{ 0 };
        int32_t guardedArtifact{ 0 };
        int32_t soldArtifact{ 0 };
        std::vector<int32_t> vaultArtifacts;
    };

    struct Floor
    {
        Maps::Map_Format::MapFormat map;

        int32_t startTile{ -1 };
        int32_t stairsTile{ -1 };
        // The guard of the stairs. This is the boss on the last floor.
        int32_t stairsGuardTile{ -1 };
        int32_t soldArtifactTile{ -1 };

        std::vector<int32_t> hunterTiles;
        std::vector<int32_t> chestTiles;
    };

    // The same configuration always produces the same floor. Every floor can be completed: all its objects can be reached.
    Floor generateFloor( const FloorConfig & config );
}
