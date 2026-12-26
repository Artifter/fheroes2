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
#include <optional>

#include "dungeon_save.h"
#include "localevent.h"

namespace fheroes2
{
    class Image;
}

namespace Dungeon
{
    class View;

    // The developer panel: everything in the game can be tried at once. It opens with F1 or `, and the game stands still behind it.
    //
    // The first change turns the run into a test one, see SavedRun::makeTest(): it has no records and no goals, and it is not saved. The run of the player stays in
    // the file as it was before.
    class DevPanel
    {
    public:
        DevPanel();
        ~DevPanel();

        DevPanel( const DevPanel & ) = delete;
        DevPanel & operator=( const DevPanel & ) = delete;

        static bool isOpeningKey( const fheroes2::Key key );

        // Must be called for every run before anything else. The panel does not change its settings between test runs.
        void attach( SavedRun & run, View & view );

        void open();
        bool isOpen() const;

        enum class Result : uint8_t
        {
            OPEN,
            CLOSED,
            // See takeNextRun().
            NEXT_RUN,
            // The application is being closed.
            QUIT
        };

        // Waits for the next frame and does everything what the player wants. It can be called only while the panel is open.
        Result update();

        // The world was changed by the last update(), so there are new events.
        bool isWorldChanged() const;
        // How much time has passed in the last frame for the picture and for the clock of enemies, in milliseconds.
        double getPictureTime() const;
        double getClockTime() const;

        // The gallery of animations has its own place instead of the dungeon. Returns false if it is not shown.
        bool drawStage();

        // The panel itself, or only the information if it is closed. The first function is called before the game is drawn, the second one after it.
        void startFrame();
        void draw( fheroes2::Image & canvas );

        // 1 is the usual speed of the game.
        double getSpeed() const;
        // The time between actions of enemies in milliseconds. 0 means the usual one.
        double getTurnDuration() const;

        // The player wants to start another test run.
        std::optional<RunSetup> takeNextRun();

    private:
        struct Data;
        std::unique_ptr<Data> _data;
    };
}
