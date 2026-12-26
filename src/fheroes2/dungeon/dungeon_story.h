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

#include "dungeon_world.h"
#include "math_base.h"

namespace fheroes2
{
    class Image;
}

namespace Dungeon
{
    // The player is a warlock. He sits in his room and steers a servant, a creature under his spell, through the dungeon. A bit more of the story is told when a floor
    // is reached for the first time. What has already been told is stored in the records.

    // ---------------------------------------------------------------- Pictures with a text

    // All of them have their own event loops and return false if the application is going to be closed.

    // It is shown only once, before the first run.
    bool showOpening();
    // Must be called after every victory and before its results.
    bool showEnding( const World & world );
    // What the warlock has found out since the last run. Nothing is shown if there is nothing new.
    bool showDiscoveries( const World & world );
    // Everything that has been told so far.
    bool showJournal();

    // ---------------------------------------------------------------- Texts for menus

    // All servants which have been sent down until now.
    int32_t getServantCount();
    // What the warlock thinks about a creature, one short sentence.
    std::string getServantRemark( const HeroType type );
    // What he says about the end of a run. The answer is always the same for the same run.
    std::string getRunRemark( const World & world );

    // The face of the warlock, it is as big as its image.
    const fheroes2::Image & getWarlockPortrait();

    // ---------------------------------------------------------------- Voice

    // The warlock says something from time to time during a run. He never speaks often, and he does not repeat himself.
    class Narrator
    {
    public:
        explicit Narrator( const World & world );
        ~Narrator();

        Narrator( const Narrator & ) = delete;
        Narrator & operator=( const Narrator & ) = delete;

        void addEvents( const std::vector<Event> & events );

        // The box stays inside of the area. He waits while something else has to be read.
        void draw( fheroes2::Image & canvas, const fheroes2::Rect & area, const double deltaTime, const bool isBusy );

    private:
        struct Data;
        std::unique_ptr<Data> _data;
    };
}
