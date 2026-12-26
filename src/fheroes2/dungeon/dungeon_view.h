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
#include <vector>

#include "dungeon_shots.h"
#include "dungeon_world.h"
#include "math_base.h"

namespace Dungeon
{
    // Time that it takes to go from one tile to another, in milliseconds.
    inline constexpr double stepDuration{ 150 };
    // The same while somebody dangerous is near: every step is a turn for enemies as well.
    inline constexpr double carefulStepDuration{ 210 };

    // A picture in true colors: 0xFFRRGGBB.
    struct Frame
    {
        int32_t width{ 0 };
        int32_t height{ 0 };
        std::vector<uint32_t> pixels;
    };

    // The most similar color of the palette of the game. Neighbouring pixels get a bit different values to hide steps between colors.
    uint8_t getNearestColorId( const uint32_t color, const int32_t x, const int32_t y );

    // Draws the floor, creatures, light and all effects. It never changes the world.
    //
    // All positions (of the camera, creatures, projectiles, particles and so on) are floating point numbers. They are rounded to real pixels of the screen only
    // when something is being drawn. The art has big pixels: every pixel of the art takes 'scale' x 'scale' pixels of the screen, but it can start at any pixel
    // of the screen. This makes the movement smooth.
    class View
    {
    public:
        explicit View( World & world );
        ~View();

        View( const View & ) = delete;
        View & operator=( const View & ) = delete;

        // Must be called after a new floor is created: forgets everything about the previous one.
        void onNewFloor();

        // Events of the last turn. The view plays them step by step.
        void addEvents( const std::vector<Event> & events );

        // Returns true while the player should wait before the next turn. It must be short: the game has to feel fast.
        bool isBusy() const;

        // Enemies have their own clock and this is the time between their actions, in milliseconds. Zero means that they act after the hero.
        void setTurnDuration( const double duration );

        // Time since the last tick of the clock, in milliseconds. Shots move smoothly because of it. Must be called for every frame.
        void setClockTime( const double time );

        // Starts all remaining events at once. It is called when the player is faster than the animation. Nothing jumps: creatures continue to move from the place
        // where they are visible now.
        void skip();

        // The hero moves freely, his place is known by somebody else. It is in pixels of the floor, the speed is in pixels per millisecond. This must be called for
        // every frame. Events about his usual steps are ignored since the first call.
        void setHeroMotion( const float x, const float y, const float speedX, const float speedY );
        // The hero goes to the middle of tiles again, like all others do.
        void stopHeroMotion();
        // Returns true if the hero is being moved by an event, for example by a jump. He cannot be controlled at this time.
        bool isHeroMoving() const;
        fheroes2::PointBase2D<float> getHeroPlace() const;

        // The hero attacks whatever is visible in this direction. Creatures with bows and magic send a shot, others hit in front of them. It is only a picture if it is
        // harmless.
        void strike( const Pos & direction, const bool isHarmless );
        // Enemies that were reached since the last call.
        std::vector<ShotHit> takeStrikes();

        // Draws the whole screen in its real resolution. The time is in milliseconds since the last call.
        void draw( Frame & frame, const int32_t scale, const double deltaTime );

        // The center of the tile on the screen.
        fheroes2::Point getTileCenter( const Pos & pos ) const;
        // The tile under the point of the screen.
        Pos getTileAt( const fheroes2::Point & point ) const;

    private:
        struct Data;
        std::unique_ptr<Data> _data;
    };
}
