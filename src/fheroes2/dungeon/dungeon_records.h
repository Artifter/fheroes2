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
#include <string>
#include <vector>

#include "dungeon_world.h"

namespace Dungeon
{
    struct RunSetup;

    // The best results of all runs with one creature. 0 means that there is no result.
    struct HeroRecord
    {
        int32_t runs{ 0 };
        int32_t wins{ 0 };
        int32_t bestFloor{ 0 };
        // In turns.
        int32_t fastestWin{ 0 };
        // During one run.
        int32_t mostKills{ 0 };
        // During all runs.
        int32_t totalKills{ 0 };
    };

    // The first try of the last daily run.
    struct DailyRecord
    {
        // The same as RunSetup::date.
        int32_t date{ 0 };
        int32_t floor{ 0 };
        int32_t kills{ 0 };
        int32_t turns{ 0 };
        bool isVictory{ false };
        // It was not given up.
        bool isFinished{ false };
    };

    struct Records
    {
        std::array<HeroRecord, static_cast<size_t>( HeroType::COUNT )> heroes;
        DailyRecord daily;
        // Goals that were reached, see FeatInfo::id.
        std::vector<std::string> feats;
        // Enemies have their own clock, otherwise they act only after the hero.
        bool isRealTime{ true };
        // Parts of the story which have already been told, see dungeon_story.cpp.
        std::vector<std::string> story;
        // The warlock says nothing during runs.
        bool isWarlockSilent{ false };

        const HeroRecord & getHero( const HeroType type ) const
        {
            return heroes[static_cast<size_t>( type )];
        }
    };

    // They are loaded from a file by the first call. A missing or a damaged file is not an error.
    Records & getRecords();
    void saveRecords();

    // What is special about the run that has just ended.
    struct RunReport
    {
        bool isBestFloor{ false };
        bool isMostKills{ false };
        bool isFastestWin{ false };
        // The date of the daily run or 0, and whether this was the first try.
        int32_t date{ 0 };
        bool isDailyResult{ false };
        // Records before this run.
        HeroRecord previous;
    };

    // Adds the result to the records and saves them. It is also called for runs that were given up.
    RunReport registerRun( const RunSetup & setup, const World & world );
}
