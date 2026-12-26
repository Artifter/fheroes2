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

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "dungeon_world.h"

namespace Dungeon
{
    // Replaces the floor with one empty bright room. The hero stands in the middle of it and nobody else is there.
    void makeTestRoom( World & world, const int32_t width, const int32_t height );

    // Checks the rules of the game without a window: floors, enemies, artifacts, abilities, saved runs and long random games. The same seed always gives the same
    // result. The run of the player is never touched.
    class SelfTest
    {
    public:
        explicit SelfTest( const uint32_t seed );

        // Does a small part of the work, it takes several milliseconds. Returns false when everything is done.
        bool step();

        // From 0 to 1.
        double getProgress() const;

        // Text lines, a new one appears after every group of checks.
        const std::vector<std::string> & getReport() const
        {
            return _report;
        }

        int32_t getFailureCount() const
        {
            return _failureCount;
        }

    private:
        struct Part
        {
            std::string name;
            int32_t count{ 0 };
            std::function<void( const int32_t )> check;
        };

        void _fail( const std::string & text, const std::string & place );
        // Everything that must be true at any moment.
        void _checkWorld( World & world, const std::string & place );
        void _checkFloor( World & world, const std::string & place );

        void _testFloors( const int32_t index );
        void _testEnemy( const int32_t index );
        void _testItem( const int32_t index );
        void _testAbility( const int32_t index );
        void _testSave( const int32_t index );
        void _testRun( const int32_t index );

        uint32_t _seed;
        std::vector<Part> _parts;
        size_t _part{ 0 };
        int32_t _index{ 0 };
        // Different problems of the current part: how many times it happened and where it happened first.
        std::map<std::string, std::pair<int32_t, std::string>> _failures;
        int32_t _failureCount{ 0 };
        std::vector<std::string> _report;
    };

    // Runs all tests and prints the report. Returns the exit code of the application: 0 if everything is fine.
    int runSelfTest();
}
