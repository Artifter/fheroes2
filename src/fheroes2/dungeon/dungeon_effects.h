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
#include <utility>
#include <vector>

namespace Dungeon
{
    struct OwnedItem;

    // The way how effects are drawn. Coordinates are in pixels of the floor, y goes down. 'alpha' is 0 .. 256.
    class EffectPainter
    {
    public:
        virtual ~EffectPainter() = default;

        virtual void drawBlock( const double x, const double y, const int32_t width, const int32_t height, const uint32_t rgb, const uint32_t alpha ) = 0;
        // Draws the picture of the artifact, the point is its center.
        virtual void drawItem( const int32_t itemId, const double x, const double y, const float size, const uint32_t alpha, const uint32_t flash ) = 0;
    };

    struct EffectLight
    {
        float x{ 0 };
        float y{ 0 };
        float radius{ 0 };
        float red{ 0 };
        float green{ 0 };
        float blue{ 0 };
    };

    enum class PowerLook : uint8_t;

    // Shows how artifacts work: every artifact has its own short animation. Some of them are visible all the time.
    class PowerEffects
    {
    public:
        void clear();

        // The power of the artifact worked at (x, y). The direction is {0, 0} if there is none. 'isBad' means that the hero was unlucky. The length is the way that
        // it has already flown, in tiles.
        void add( const int32_t itemId, const bool isOnHero, const float x, const float y, const float directionX, const float directionY, const bool isBad,
                  const float length = 1 );

        void update( const double deltaTime, const std::vector<OwnedItem> & items, const float heroX, const float heroY, const bool isHeroLookingLeft );

        // Under the creatures.
        void drawGround( EffectPainter & painter ) const;
        // Over the creatures.
        void drawAir( EffectPainter & painter ) const;

        std::vector<EffectLight> getLights() const;

    private:
        struct Effect
        {
            PowerLook look;
            int32_t itemId{ 0 };
            bool isOnHero{ false };
            bool isBad{ false };
            float x{ 0 };
            float y{ 0 };
            float directionX{ 0 };
            float directionY{ 0 };
            float length{ 1 };
            uint32_t seed{ 0 };
            double time{ 0 };
            double duration{ 500 };
        };

        // The picture of the artifact which flies up.
        struct Badge
        {
            int32_t itemId{ 0 };
            int32_t slot{ 0 };
            double time{ 0 };
        };

        void _draw( EffectPainter & painter, const Effect & effect, const bool isGround ) const;

        std::vector<Effect> _effects;
        std::vector<Badge> _badges;
        // When the picture of every artifact was shown last time. Artifacts which work all the time do not show it again and again.
        std::vector<std::pair<int32_t, double>> _badgeTimes;
        uint32_t _nextSeed{ 1 };

        double _time{ 0 };
        float _heroX{ 0 };
        float _heroY{ 0 };

        // The magic eye which flies near the hero.
        bool _isEyePresent{ false };
        float _eyeX{ 0 };
        float _eyeY{ 0 };
        // Stars of the astrolabe, the angle is in radians.
        bool _areStarsPresent{ false };
        int32_t _starsPlace{ 0 };
        float _starsAngle{ 0 };
        // Small particles around the hero.
        std::vector<uint32_t> _auras;
    };
}
