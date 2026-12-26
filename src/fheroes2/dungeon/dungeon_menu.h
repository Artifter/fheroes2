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
#include <string>
#include <vector>

#include "dungeon_records.h"
#include "dungeon_world.h"
#include "math_base.h"

namespace fheroes2
{
    class Image;
}

namespace Dungeon
{
    struct FeatInfo;
    struct RunSetup;
    class SavedRun;

    // Everything that is drawn above the game: health, torch, gold, items, combo, minimap, log, big announcements, description of an item under the hero or under
    // the mouse cursor.
    struct Frame;

    class Hud
    {
    public:
        explicit Hud( World & world );
        ~Hud();

        Hud( const Hud & ) = delete;
        Hud & operator=( const Hud & ) = delete;

        void onNewFloor();
        void addEvents( const std::vector<Event> & events );
        // Shows for some time that a goal was reached.
        void announce( const FeatInfo & feat );

        // Frames, hearts and so on. It must be drawn before grabScreen(), because it has more colors than the canvas. 'scale' is the size of pixels of the canvas.
        void drawArt( Frame & frame, const int32_t scale ) const;

        // 'tileUnderCursor' is the tile of the floor which the mouse points at.
        void draw( fheroes2::Image & canvas, const double deltaTime, const Pos & tileUnderCursor );

    private:
        struct Data;
        std::unique_ptr<Data> _data;
    };

    // All these functions have their own event loops and draw on the canvas.

    enum class StartType : uint8_t
    {
        QUIT,
        CONTINUE,
        NEW_RUN,
        DAILY_RUN,
        // Nothing is saved, and the developer panel is open.
        TEST_RUN
    };

    struct StartChoice
    {
        StartType type{ StartType::QUIT };
        // For new runs.
        HeroType heroType{ HeroType::PIKEMAN };
    };

    // 'savedRun' is the run that can be continued or nullptr. The notice is shown under the title if it is not empty.
    StartChoice showHeroSelection( const SavedRun * savedRun, const RunSetup & dailySetup, const std::string & notice );

    enum class PauseResult : uint8_t
    {
        CONTINUE,
        RESTART,
        LEAVE,
        // The menu has to be shown again after this.
        TOGGLE_FULL_SCREEN,
        TOGGLE_REAL_TIME
    };

    // The list of all items with descriptions, controls and the choice what to do. The game is visible behind it.
    PauseResult showPause( const World & world );

    // Results of the run after a death or a victory. Returns true if the player wants to play again at once with the same creature.
    // Otherwise the hero selection is shown.
    bool showResults( const World & world, const RunReport & report, const std::vector<const FeatInfo *> & reachedGoals );

    // ---------------------------------------------------------------- Sounds

    // Is called when the event becomes visible.
    void playEventSound( const Event & event, const World & world );
    void playFloorMusic( const World & world );
}
