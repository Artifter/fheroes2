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
#include <memory>
#include <string>
#include <vector>

#include "dungeon_menu.h"
#include "dungeon_view.h"
#include "dungeon_world.h"

namespace fheroes2
{
    class Image;
}

namespace Dungeon
{
    // All animations of the game one by one. They are played by the usual rules and by the usual view, but in a separate room, so the run of the player does not
    // know about it.
    class Gallery
    {
    public:
        enum class Group : uint8_t
        {
            ARTIFACTS,
            DEATHS,
            EXPLOSIONS,
            STATUSES,
            ABILITIES,
            CREATURES,
            HEROES,
            FLOOR,
            OTHER,

            COUNT
        };

        Gallery();

        static const char * getGroupName( const Group group );

        int32_t getCount() const
        {
            return static_cast<int32_t>( _scenes.size() );
        }

        int32_t getCurrent() const
        {
            return _current;
        }

        // It can be any number, the list has no ends.
        void play( const int32_t index );
        void playGroup( const Group group );

        Group getGroup() const;
        const std::string & getName() const;
        const std::string & getText() const;

        // The next animation starts when the current one is over, otherwise the same one is repeated.
        bool isAutomatic{ true };

        // Makes everything that has to happen during this time, in milliseconds. Returns true if another animation has started.
        bool update( const double time );

        // Draws the floor to the frame and everything else to the canvas. The caller has to call mergeCanvas().
        void draw( const double time );

    private:
        struct Step
        {
            // From the start of the animation.
            double time{ 0 };
            std::function<void( World & )> action;
        };

        struct Scene
        {
            Group group{ Group::OTHER };
            std::string name;
            std::string text;
            double duration{ 0 };
            // Prepares the room.
            std::function<void( World & )> prepare;
            std::vector<Step> steps;
            // Enemies act on their own.
            bool isClockRunning{ false };
        };

        Scene & _add( const Group group, std::string name, std::string text, const double duration );
        void _makeScenes();
        void _showEvents();

        std::vector<Scene> _scenes;
        int32_t _current{ 0 };
        double _time{ 0 };
        double _clockTime{ 0 };
        int32_t _clockGroup{ 0 };
        size_t _nextStep{ 0 };

        std::unique_ptr<World> _world;
        std::unique_ptr<View> _view;
        std::unique_ptr<Hud> _hud;
        // The name of the floor must not cover the animation.
        bool _isNameHidden{ false };
    };
}
