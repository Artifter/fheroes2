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
#include <functional>
#include <vector>

#include "dungeon_effects.h"
#include "dungeon_world.h"

namespace Dungeon
{
    // An enemy as it is visible now, which is not always the middle of its tile.
    struct VisibleTarget
    {
        int32_t actorId{ 0 };
        float x{ 0 };
        float y{ 0 };
        // Half of the body.
        float radius{ 15 };
    };

    struct ShotHit
    {
        int32_t actorId{ 0 };
        Pos direction;
    };

    // Shots of the hero. They fly freely, hit what is visible and know nothing about rules. All coordinates are in pixels of the floor, the speed is in pixels per
    // millisecond, the time is in milliseconds.
    class HeroShots
    {
    public:
        struct Shot
        {
            Element element{ Element::PHYSICAL };
            // An arrow or a ball of magic.
            bool isArrow{ false };
            // It cannot hurt anybody, it is only a picture.
            bool isHarmless{ false };
            Pos direction;
            // The hero gives a part of his own speed to the shot.
            float driftX{ 0 };
            float driftY{ 0 };
            float range{ 0 };
            // The weapon has to swing first.
            double delay{ 0 };

            // Filled later.
            float x{ 0 };
            float y{ 0 };
            float way{ 0 };
            double age{ 0 };
        };

        void clear();
        void add( const Shot & shot );
        void update( const double deltaTime, const float heroX, const float heroY, const std::vector<VisibleTarget> & targets,
                     const std::function<bool( const Pos & )> & isWall );

        std::vector<ShotHit> takeHits();

        void draw( EffectPainter & painter ) const;
        std::vector<EffectLight> getLights() const;

    private:
        struct Spark
        {
            float x{ 0 };
            float y{ 0 };
            float z{ 0 };
            float speedX{ 0 };
            float speedY{ 0 };
            float speedZ{ 0 };
            float gravity{ 0 };
            float life{ 0 };
            float maxLife{ 1 };
            uint32_t color{ 0 };
            int32_t size{ 2 };
        };

        float _getRandom( const float from, const float to );
        void _addSpark( const Shot & shot, const float speedX, const float speedY, const float speedZ, const float gravity, const float life, const int32_t size );
        void _burst( const Shot & shot, const bool isHit );

        std::vector<Shot> _shots;
        std::vector<ShotHit> _hits;
        std::vector<Spark> _sparks;
        uint32_t _randomState{ 12345 };
    };
}
