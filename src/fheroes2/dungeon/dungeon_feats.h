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
#include <optional>
#include <vector>

#include "dungeon_world.h"

namespace Dungeon
{
    struct Records;

    // Counts what goals need to know about the current run. It has to see every action.
    struct RunTracker
    {
        int32_t killsInTurn{ 0 };
        // Kills in a row without losing health.
        int32_t killsUnhurt{ 0 };
        bool isWallBroken{ false };
        bool isEnemyThrownIntoChasm{ false };
        bool isKillInDarkness{ false };

        void update( const World & world, const std::vector<Event> & events );

    private:
        int32_t _lastKills{ 0 };
        int32_t _lastDamageTaken{ 0 };
    };

    // A goal with a reward: a creature to play with or an artifact that can be found from now on.
    struct FeatInfo
    {
        // The name in the file with records. It must never change.
        const char * id{ "" };
        // What to do, one short sentence.
        const char * goal{ "" };

        std::optional<HeroType> hero;
        // ID of an item, see dungeon_items.h.
        int32_t itemId{ 0 };

        // Something that has to happen during one run.
        bool ( *isDone )( const World & world, const RunTracker & tracker ){ nullptr };
        // Something that is collected during all runs. The world is nullptr if there is no current run.
        int32_t ( *getTotal )( const Records & records, const World * world ){ nullptr };
        int32_t target{ 0 };
    };

    // Easier goals go first.
    const std::vector<FeatInfo> & getFeats();

    bool isFeatDone( const FeatInfo & feat );

    // The goal that must be reached to play with this creature or nullptr if it can be chosen already.
    const FeatInfo * getLock( const HeroType type );
    // Artifacts that cannot be found yet.
    std::vector<int32_t> getLockedItems();

    // Returns goals that have just been reached. They are stored in the records at once.
    std::vector<const FeatInfo *> checkFeats( const World & world, const RunTracker & tracker );
}
