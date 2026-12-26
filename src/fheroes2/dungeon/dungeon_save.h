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
#include <fstream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "dungeon_feats.h"
#include "dungeon_world.h"

namespace Dungeon
{
    // Everything that a run depends on. The same setup and the same actions always lead to the same result.
    struct RunSetup
    {
        HeroType heroType{ HeroType::PIKEMAN };
        uint32_t seed{ 0 };
        // Artifacts that the player had not unlocked when the run began.
        std::vector<int32_t> lockedItems;
        // The date of a daily run as a number, for example 20261231, or 0 for usual runs.
        int32_t date{ 0 };
    };

    // Everybody gets the same creature, the same dungeon and all artifacts on the same day.
    RunSetup getDailySetup();

    // The same numbers mean that the state of the run is the same.
    uint32_t getChecksum( World & world );

    // The path to a file next to the settings of the game.
    std::string getUserFilePath( const std::string & name );
    // The only run of the player.
    std::string getSaveFilePath();

    // A run that cannot be lost. Every action is written to a file at once, together with the checksum of the world after it. The run is continued by repeating all
    // these actions, and checksums show whether the rules of the game are still the same as they were.
    class SavedRun
    {
    public:
        // Starts a new run. It replaces the one that was saved before in the same file. Nothing is written if there is no path.
        SavedRun( const RunSetup & setup, std::string path );

        SavedRun( const SavedRun & ) = delete;
        SavedRun & operator=( const SavedRun & ) = delete;

        enum class LoadResult : uint8_t
        {
            NOTHING,
            LOADED,
            // The file is damaged or belongs to another version of the game.
            UNUSABLE
        };

        // Returns the run which was not finished, or nullptr. Unusable files are deleted.
        static std::unique_ptr<SavedRun> load( LoadResult & result, const std::string & path );

        const RunSetup & getSetup() const
        {
            return _setup;
        }

        World & getWorld()
        {
            return *_world;
        }

        const World & getWorld() const
        {
            return *_world;
        }

        // The same as World::act(). The file is deleted when the run ends.
        bool act( const Action & action );

        // Nobody is going to continue this run.
        void remove();

        // From now on this is a test run: the player is changing the world with the developer panel, so it does not count and is not saved. The file still contains
        // the run as it was before this moment.
        void makeTest();

        bool isTest() const
        {
            return _path.empty();
        }

        // Must be called after changes of the world that were made not by act(). They are possible only in test runs.
        void collectEvents();

        // Returns all events since the last call.
        std::vector<Event> takeEvents()
        {
            return std::exchange( _events, {} );
        }

        const RunTracker & getTracker() const
        {
            return _tracker;
        }

    private:
        SavedRun() = default;

        bool _replay( const std::vector<uint8_t> & data );

        RunSetup _setup;
        std::unique_ptr<World> _world;
        RunTracker _tracker;
        std::vector<Event> _events;
        std::string _path;
        std::ofstream _file;
    };
}
