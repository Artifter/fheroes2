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
#include <string>

#include "dungeon_world.h"

// Rules of special rooms and of everything that stands in them. The generator of floors only places them.
namespace Dungeon
{
    struct FixtureInfo
    {
        std::string title;
        std::string text;
        // Without discounts, see World::getPrice().
        int32_t goldPrice{ 0 };
    };

    FixtureInfo getFixtureInfo( const World & world, const Fixture & fixture );

    // Returns nullptr if there is nothing.
    const Fixture * getFixture( const Floor & floor, const Pos & pos );

    // The hero walks into something. Returns false if nothing has happened and no time passes.
    bool useFixture( World & world, const Pos & pos );

    // Nothing happens if there is no powder keg.
    void igniteKeg( World & world, const Pos & pos, const int32_t turns );

    // The first visit of a special room: tells what to do there.
    void announceRoom( World & world, const Room & room );

    // Tells what is wrong with this floor, if there is something.
    void announceFloorEvent( World & world );

    // The curse of a chest.
    void wakeEverybody( World & world, const Pos & chest );

    // Must be called when the hero takes an artifact.
    void startTrial( World & world );

    // Must be called every turn: broken floors, burning kegs, waves and so on.
    void updateHazards( World & world );
}
