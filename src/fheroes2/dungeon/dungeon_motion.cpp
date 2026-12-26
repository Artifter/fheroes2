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

#include "dungeon_motion.h"

#include <algorithm>
#include <cmath>

namespace
{
    using Dungeon::HeroMotion;
    using Dungeon::Pos;

    // The movement is calculated in small parts, so walls work in the same way for any frame rate.
    constexpr double maxStepDuration{ 1000.0 / 240 };

    // The speed gets closer to the wanted one exponentially: 95% of the way takes 3 such periods. Milliseconds.
    constexpr float startPeriod{ 32 };
    constexpr float turnPeriod{ 24 };
    constexpr float stopPeriod{ 42 };

    // The center must go a bit further than the border, otherwise the hero would make a lot of turns while standing on the border.
    constexpr float borderMargin{ 2 };
    // The center stops before the border of a closed tile.
    constexpr float lineGap{ 1 };
    // The distance between the center and the border of a tile with a creature. Two bodies must not cover each other.
    constexpr float creatureGap{ 18 };
    // The hero in the middle of a tile reaches everybody around him at once.
    constexpr float creatureReserve{ 7 };
    // Pixels per millisecond.
    constexpr float creaturePushSpeed{ 0.09F };
    constexpr float bounceSpeed{ 0.13F };
    // It is faster than any walk. A wall can also appear next to the body, for example when bars close, so it must not be too fast.
    constexpr float wallPushSpeed{ 0.45F };

    // The way to a passage is found if it is not further than this.
    constexpr float helpDistance{ 15 };
    constexpr float helpPower{ 0.7F };

    int32_t toTile( const float value )
    {
        return static_cast<int32_t>( std::floor( value / HeroMotion::tileSize ) );
    }
}

namespace Dungeon
{
    void HeroMotion::reset( const Pos & tile, const float x, const float y )
    {
        const float left = static_cast<float>( tile.x ) * tileSize;
        const float top = static_cast<float>( tile.y ) * tileSize;
        _tile = tile;
        _x = std::clamp( x, left - borderMargin, left + tileSize + borderMargin );
        _y = std::clamp( y, top - borderMargin, top + tileSize + borderMargin );
        _speedX = 0;
        _speedY = 0;
        _touch = {};
        _isAtWall = false;
        _crossing.reset();
    }

    double HeroMotion::update( const double time, const BarrierAt & barrierAt )
    {
        double rest = time;

        while ( !_findCrossing() && rest > 0 ) {
            // All parts have the same length: a short last one would be a waste of time.
            const double part = rest / std::ceil( rest / maxStepDuration );
            _makeStep( static_cast<float>( part ), barrierAt );
            rest = ( rest - part < 0.001 ) ? 0 : rest - part;
        }

        return rest;
    }

    void HeroMotion::accept()
    {
        if ( _crossing ) {
            _tile = _tile + *_crossing;
            _crossing.reset();
        }
    }

    void HeroMotion::refuse()
    {
        if ( !_crossing ) {
            return;
        }

        const Pos direction = *_crossing;
        _crossing.reset();

        const float left = static_cast<float>( _tile.x ) * tileSize - borderMargin;
        const float top = static_cast<float>( _tile.y ) * tileSize - borderMargin;
        if ( direction.x != 0 ) {
            _x = std::clamp( _x, left, left + tileSize + borderMargin * 2 );
        }
        if ( direction.y != 0 ) {
            _y = std::clamp( _y, top, top + tileSize + borderMargin * 2 );
        }
        bounce( direction * -1, bounceSpeed );
    }

    void HeroMotion::bounce( const Pos & direction, const float speed )
    {
        if ( direction.x != 0 ) {
            _speedX = static_cast<float>( direction.x ) * speed;
        }
        if ( direction.y != 0 ) {
            _speedY = static_cast<float>( direction.y ) * speed;
        }
    }

    bool HeroMotion::_findCrossing()
    {
        if ( _crossing ) {
            return true;
        }

        const float partX = _x - static_cast<float>( _tile.x ) * tileSize;
        const float partY = _y - static_cast<float>( _tile.y ) * tileSize;

        // A diagonal way consists of two steps.
        if ( partX < -borderMargin || partX > tileSize + borderMargin ) {
            _crossing = Pos{ partX < 0 ? -1 : 1, 0 };
        }
        else if ( partY < -borderMargin || partY > tileSize + borderMargin ) {
            _crossing = Pos{ 0, partY < 0 ? -1 : 1 };
        }

        return _crossing.has_value();
    }

    Pos HeroMotion::_findHelp( const BarrierAt & barrierAt ) const
    {
        // Only for those who go straight to a wall.
        if ( !_isAtWall || ( _input.x != 0 ) == ( _input.y != 0 ) ) {
            return {};
        }

        const bool isVertical = _input.y != 0;
        const float place = isVertical ? _x - static_cast<float>( _tile.x ) * tileSize : _y - static_cast<float>( _tile.y ) * tileSize;
        const int32_t side = place < tileSize / 2 ? -1 : 1;
        const Pos aside = isVertical ? Pos{ side, 0 } : Pos{ 0, side };

        if ( barrierAt( _tile + _input ) != Barrier::WALL ) {
            // The passage is in front of the hero but its corner is in the way.
            return aside * -1;
        }

        // The passage is a bit aside.
        const float distance = side < 0 ? place : tileSize - place;
        if ( distance <= helpDistance && barrierAt( _tile + aside ) == Barrier::NONE && barrierAt( _tile + aside + _input ) == Barrier::NONE ) {
            return aside;
        }

        return {};
    }

    void HeroMotion::_makeStep( const float time, const BarrierAt & barrierAt )
    {
        const bool isMoving = _input.x != 0 || _input.y != 0;
        const float power = ( _input.x != 0 && _input.y != 0 ) ? _topSpeed * 0.70711F : _topSpeed;

        const Pos help = _findHelp( barrierAt );
        const float targetX = static_cast<float>( _input.x ) * power + static_cast<float>( help.x ) * power * helpPower;
        const float targetY = static_cast<float>( _input.y ) * power + static_cast<float>( help.y ) * power * helpPower;

        // The exact solution: the result does not depend on the length of the step.
        const auto accelerate = [this, isMoving, time]( float & speed, const float target, const float placeInTile ) {
            float period = startPeriod;
            if ( !isMoving ) {
                period = stopPeriod;
                if ( _isCareful ) {
                    // The body slides for speed * period pixels.
                    const float distance = speed > 0 ? tileSize - lineGap - placeInTile : placeInTile - lineGap;
                    const float limit = std::max( distance, 0.0F ) / period;
                    speed = std::clamp( speed, -limit, limit );
                }
            }
            else if ( target * speed < 0 || std::fabs( target ) < std::fabs( speed ) ) {
                period = turnPeriod;
            }

            const float decay = std::exp( -time / period );
            const float difference = speed - target;
            speed = target + difference * decay;
            return target * time + difference * period * ( 1 - decay );
        };

        const float left = static_cast<float>( _tile.x ) * tileSize;
        const float top = static_cast<float>( _tile.y ) * tileSize;
        const float shiftX = accelerate( _speedX, targetX, _x - left );
        const float shiftY = accelerate( _speedY, targetY, _y - top );

        _touch = {};
        _isAtWall = false;

        const auto move = [&barrierAt, time]( float & position, float & speed, const float shift, const float tileStart, const Pos & tile, const Pos & axis ) {
            const float before = position;
            position += shift;

            for ( const int32_t side : { -1, 1 } ) {
                const Barrier barrier = barrierAt( tile + axis * side );
                if ( barrier != Barrier::CREATURE && barrier != Barrier::LINE ) {
                    continue;
                }

                const float gap = barrier == Barrier::CREATURE ? creatureGap : lineGap;
                const float sign = static_cast<float>( side );
                const float border = side < 0 ? tileStart + gap : tileStart + tileSize - gap;
                // How far the body is behind the border.
                const float depthBefore = std::max( ( before - border ) * sign, 0.0F );
                const float depth = ( position - border ) * sign;
                if ( depth <= 0 ) {
                    continue;
                }

                // Those who are already there are pushed back slowly.
                const float allowed = barrier == Barrier::CREATURE ? std::max( depthBefore - creaturePushSpeed * time, 0.0F ) : depthBefore;
                position = border + std::min( depth, allowed ) * sign;
                if ( speed * sign > 0 ) {
                    speed = 0;
                }
            }
        };

        move( _x, _speedX, shiftX, left, _tile, { 1, 0 } );
        _pushOutOfWalls( time, barrierAt );
        move( _y, _speedY, shiftY, top, _tile, { 0, 1 } );
        _pushOutOfWalls( time, barrierAt );

        // The input is asking for something which is impossible.
        const auto isTouching = [this, &barrierAt]( const int32_t input, const float place, const Pos & axis ) {
            if ( input == 0 ) {
                return 0;
            }
            const Barrier barrier = barrierAt( _tile + axis * input );
            if ( barrier == Barrier::NONE ) {
                return 0;
            }
            const float reserve = barrier == Barrier::CREATURE ? creatureReserve : 0.6F;
            const float gap = barrier == Barrier::WALL ? bodyRadius : ( barrier == Barrier::CREATURE ? creatureGap : lineGap );
            const float distance = input > 0 ? tileSize - place : place;
            return distance <= gap + reserve ? input : 0;
        };
        _touch = { isTouching( _input.x, _x - left, { 1, 0 } ), isTouching( _input.y, _y - top, { 0, 1 } ) };
    }

    void HeroMotion::_pushOutOfWalls( const float time, const BarrierAt & barrierAt )
    {
        const Pos center{ toTile( _x ), toTile( _y ) };

        // Sides are more important than corners.
        constexpr Pos around[] = { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 }, { -1, -1 }, { 1, -1 }, { -1, 1 }, { 1, 1 } };
        for ( const Pos & shift : around ) {
            const Pos tile = center + shift;
            if ( barrierAt( tile ) != Barrier::WALL ) {
                continue;
            }

            const float left = static_cast<float>( tile.x ) * tileSize;
            const float top = static_cast<float>( tile.y ) * tileSize;
            const float dx = _x - std::clamp( _x, left, left + tileSize );
            const float dy = _y - std::clamp( _y, top, top + tileSize );
            const float distance = std::hypot( dx, dy );
            if ( distance >= bodyRadius || distance < 0.001F ) {
                continue;
            }

            const float normalX = dx / distance;
            const float normalY = dy / distance;
            const float push = std::min( bodyRadius - distance, wallPushSpeed * time );
            _x += normalX * push;
            _y += normalY * push;
            _isAtWall = true;

            // The speed along the wall stays.
            const float speed = _speedX * normalX + _speedY * normalY;
            if ( speed < 0 ) {
                _speedX -= normalX * speed;
                _speedY -= normalY * speed;
            }
        }
    }
}
