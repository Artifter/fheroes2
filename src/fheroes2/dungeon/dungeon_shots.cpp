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

#include "dungeon_shots.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

namespace
{
    using Dungeon::Element;

    constexpr float tile{ 48 };
    // 10 tiles per second: it is possible to follow the shot with eyes and to miss a running enemy.
    constexpr float shotSpeed{ 0.50F };
    // A shot flies above its place on the floor.
    constexpr float shotHeight{ 17 };
    // The enemy in the same row is always hit, wherever the hero stands on his tile.
    constexpr float sideRadius{ 27 };

    struct Colors
    {
        uint32_t light;
        uint32_t middle;
        uint32_t dark;
    };

    Colors getColors( const Element element, const bool isArrow )
    {
        switch ( element ) {
        case Element::FIRE:
            return { 0xFFE478, 0xFF8C28, 0xB42C0C };
        case Element::ICE:
            return { 0xE6FFFF, 0x82DCF0, 0x327CA0 };
        case Element::LIGHTNING:
            return { 0xFFFFE0, 0xFFE65A, 0xB07818 };
        case Element::POISON:
            return { 0xE6FF96, 0x82D23C, 0x2C6E1E };
        case Element::HOLY:
            return { 0xFFFFFF, 0xFFF0AA, 0xC09040 };
        default:
            break;
        }
        return isArrow ? Colors{ 0xFFF4D2, 0xDCB478, 0x785028 } : Colors{ 0xD2DCFF, 0x8278FF, 0x3C28AA };
    }

    // The arrow looks to the right. Feathers, shaft and head.
    constexpr std::array<const char *, 7> arrowPicture{ "KKK...............", ".KFFKK.......KK...", "..KFfFKKKKKKKKSKK.", "...BbBbBbBbBbBSSSK", "..KFfFKKKKKKKKSKK.",
                                                        ".KFFKK.......KK...", "KKK..............." };
}

namespace Dungeon
{
    void HeroShots::clear()
    {
        _shots.clear();
        _hits.clear();
        _sparks.clear();
    }

    void HeroShots::add( const Shot & shot )
    {
        _shots.push_back( shot );
    }

    std::vector<ShotHit> HeroShots::takeHits()
    {
        return std::exchange( _hits, {} );
    }

    // It is only for pictures, so it does not belong to the random numbers of the world.
    float HeroShots::_getRandom( const float from, const float to )
    {
        _randomState = _randomState * 1664525U + 1013904223U;
        return from + ( to - from ) * static_cast<float>( _randomState >> 16U ) / 65535.0F;
    }

    void HeroShots::_addSpark( const Shot & shot, const float speedX, const float speedY, const float speedZ, const float gravity, const float life, const int32_t size )
    {
        constexpr size_t maxSparks{ 400 };
        if ( _sparks.size() >= maxSparks ) {
            return;
        }

        const Colors colors = getColors( shot.element, shot.isArrow );
        Spark spark;
        spark.x = shot.x + _getRandom( -2, 2 );
        spark.y = shot.y + _getRandom( -2, 2 );
        spark.z = shotHeight + _getRandom( -2, 2 );
        spark.speedX = speedX;
        spark.speedY = speedY;
        spark.speedZ = speedZ;
        spark.gravity = gravity;
        spark.life = life;
        spark.maxLife = life;
        spark.color = _getRandom( 0, 1 ) < 0.5F ? colors.light : colors.middle;
        spark.size = size;
        _sparks.push_back( spark );
    }

    // Splinters fly back and aside when it hits something. Otherwise it only falls down.
    void HeroShots::_burst( const Shot & shot, const bool isHit )
    {
        const int32_t count = isHit ? ( shot.isArrow && shot.element == Element::PHYSICAL ? 10 : 20 ) : 7;
        for ( int32_t i = 0; i < count; ++i ) {
            const float angle = _getRandom( 0, 6.2832F );
            const float power = isHit ? _getRandom( 0.02F, 0.13F ) : _getRandom( 0.01F, 0.05F );
            const float back = isHit ? -0.05F : 0.03F;
            _addSpark( shot, std::cos( angle ) * power + static_cast<float>( shot.direction.x ) * back,
                       std::sin( angle ) * power * 0.7F + static_cast<float>( shot.direction.y ) * back, isHit ? _getRandom( 0.0F, 0.12F ) : 0.0F, 0.0004F,
                       _getRandom( 140, 360 ), isHit && i % 3 == 0 ? 3 : 2 );
        }
    }

    void HeroShots::update( const double deltaTime, const float heroX, const float heroY, const std::vector<VisibleTarget> & targets,
                            const std::function<bool( const Pos & )> & isWall )
    {
        for ( Spark & spark : _sparks ) {
            const float time = static_cast<float>( deltaTime );
            spark.life -= time;
            spark.x += spark.speedX * time;
            spark.y += spark.speedY * time;
            spark.z += spark.speedZ * time;
            spark.speedZ -= spark.gravity * time;
            if ( spark.z < 0 ) {
                spark.z = 0;
                spark.speedX *= 0.6F;
                spark.speedY *= 0.6F;
                spark.speedZ = 0;
            }
        }
        _sparks.erase( std::remove_if( _sparks.begin(), _sparks.end(), []( const Spark & spark ) { return spark.life <= 0; } ), _sparks.end() );

        const auto moveShot = [this, deltaTime, heroX, heroY, &targets, &isWall]( Shot & shot ) {
            double timeLeft = deltaTime;
            if ( shot.delay > 0 ) {
                const double wait = std::min( shot.delay, timeLeft );
                shot.delay -= wait;
                timeLeft -= wait;
                shot.x = heroX;
                shot.y = heroY;
                if ( shot.delay > 0 ) {
                    return true;
                }
                for ( int32_t i = 0; i < 6; ++i ) {
                    _addSpark( shot, static_cast<float>( shot.direction.x ) * _getRandom( 0.05F, 0.16F ) + _getRandom( -0.04F, 0.04F ),
                               static_cast<float>( shot.direction.y ) * _getRandom( 0.05F, 0.16F ) + _getRandom( -0.04F, 0.04F ), 0, 0, _getRandom( 90, 180 ), 2 );
                }
            }
            shot.age += timeLeft;

            // Small steps, so nothing is skipped.
            constexpr double stepTime{ 6 };
            for ( ; timeLeft > 0; timeLeft -= stepTime ) {
                const float time = static_cast<float>( std::min( timeLeft, stepTime ) );
                shot.x += ( static_cast<float>( shot.direction.x ) * shotSpeed + shot.driftX ) * time;
                shot.y += ( static_cast<float>( shot.direction.y ) * shotSpeed + shot.driftY ) * time;
                shot.way += shotSpeed * time;

                const auto isTouched = [&shot]( const VisibleTarget & target ) {
                    const float dx = std::fabs( target.x - shot.x );
                    const float dy = std::fabs( target.y - shot.y );
                    const float side = std::max( sideRadius, target.radius + 6 );
                    return shot.direction.x != 0 ? ( dx <= target.radius && dy <= side ) : ( dy <= target.radius && dx <= side );
                };
                const auto target = std::find_if( targets.begin(), targets.end(), isTouched );
                if ( target != targets.end() ) {
                    if ( !shot.isHarmless ) {
                        _hits.push_back( { target->actorId, shot.direction } );
                    }
                    _burst( shot, true );
                    return false;
                }

                if ( isWall( { static_cast<int32_t>( std::floor( shot.x / tile ) ), static_cast<int32_t>( std::floor( shot.y / tile ) ) } ) ) {
                    _burst( shot, true );
                    return false;
                }
                if ( shot.way > shot.range ) {
                    _burst( shot, false );
                    return false;
                }
            }

            if ( !shot.isArrow || shot.element != Element::PHYSICAL ) {
                _addSpark( shot, _getRandom( -0.02F, 0.02F ), _getRandom( -0.02F, 0.02F ), 0, 0, _getRandom( 130, 280 ), 2 );
                _addSpark( shot, _getRandom( -0.02F, 0.02F ), _getRandom( -0.02F, 0.02F ), 0, 0, _getRandom( 130, 280 ), 3 );
            }
            return true;
        };
        _shots.erase( std::remove_if( _shots.begin(), _shots.end(), [&moveShot]( Shot & shot ) { return !moveShot( shot ); } ), _shots.end() );
    }

    void HeroShots::draw( EffectPainter & painter ) const
    {
        for ( const Shot & shot : _shots ) {
            if ( shot.delay > 0 ) {
                continue;
            }

            const Colors colors = getColors( shot.element, shot.isArrow );
            const double x = static_cast<double>( shot.x );
            const double y = static_cast<double>( shot.y - shotHeight );

            // The shadow on the floor shows the real place.
            painter.drawBlock( x - 5, y + static_cast<double>( shotHeight ) + 8, 10, 2, 0, 90 );
            painter.drawBlock( x - 3, y + static_cast<double>( shotHeight ) + 7, 6, 4, 0, 60 );

            if ( shot.isArrow ) {
                // The trail.
                for ( int32_t i = 0; i < 26; ++i ) {
                    painter.drawBlock( x - shot.direction.x * ( 10 + i ) - 0.5, y - shot.direction.y * ( 10 + i ) - 0.5, 1, 1, colors.light,
                                       static_cast<uint32_t>( 120 - i * 4 ) );
                }

                const int32_t width = 18;
                const int32_t height = static_cast<int32_t>( arrowPicture.size() );
                for ( int32_t row = 0; row < height; ++row ) {
                    for ( int32_t column = 0; column < width; ++column ) {
                        uint32_t color = 0;
                        switch ( arrowPicture[static_cast<size_t>( row )][column] ) {
                        case 'K':
                            color = 0x1E1008;
                            break;
                        case 'F':
                            color = 0xF0F0F6;
                            break;
                        case 'f':
                            color = 0xC83228;
                            break;
                        case 'B':
                            color = 0xDCB478;
                            break;
                        case 'b':
                            color = 0xBE8C50;
                            break;
                        case 'S':
                            color = shot.element == Element::PHYSICAL ? 0xF0F4FFU : colors.middle;
                            break;
                        default:
                            continue;
                        }
                        const int32_t along = column - width / 2;
                        const int32_t aside = row - height / 2;
                        painter.drawBlock( x + shot.direction.x * along - shot.direction.y * aside, y + shot.direction.y * along + shot.direction.x * aside, 1, 1, color,
                                           256 );
                    }
                }
                continue;
            }

            // The ball of magic beats like a heart and is stretched by its speed.
            const float pulse = 0.5F + 0.5F * std::sin( static_cast<float>( shot.age ) * 0.035F );
            const float radius = 6.5F + pulse * 1.2F;
            for ( int32_t dy = -10; dy <= 10; ++dy ) {
                for ( int32_t dx = -10; dx <= 10; ++dx ) {
                    const int32_t along = dx * shot.direction.x + dy * shot.direction.y;
                    const float aside = static_cast<float>( dx * shot.direction.y + dy * shot.direction.x );
                    const float front = static_cast<float>( along ) * ( along > 0 ? 1.05F : 0.78F );
                    const float distance = std::hypot( front, aside ) / radius;
                    if ( distance > 1.16F ) {
                        continue;
                    }
                    const uint32_t color = distance > 1.0F ? 0x100818U : ( distance > 0.74F ? colors.dark : ( distance > 0.42F ? colors.middle : ( distance > 0.26F ? colors.light : 0xFFFFFFU ) ) );
                    painter.drawBlock( x + dx, y + dy, 1, 1, color, distance > 1.0F ? 200U : 256U );
                }
            }
            // Two sparks run around it.
            for ( int32_t i = 0; i < 2; ++i ) {
                const float angle = static_cast<float>( shot.age ) * 0.022F + static_cast<float>( i ) * 3.1416F;
                painter.drawBlock( x + static_cast<double>( std::cos( angle ) * 10.5F ) - 1, y + static_cast<double>( std::sin( angle ) * 6.0F ) - 1, 2, 2, colors.light, 256 );
            }
        }

        for ( const Spark & spark : _sparks ) {
            const float part = std::clamp( spark.life / spark.maxLife, 0.0F, 1.0F );
            const int32_t size = part < 0.4F ? std::max( spark.size - 1, 1 ) : spark.size;
            painter.drawBlock( static_cast<double>( spark.x ) - size * 0.5, static_cast<double>( spark.y - spark.z ) - size * 0.5, size, size, spark.color,
                               static_cast<uint32_t>( std::min( part * 2, 1.0F ) * 256 ) );
        }
    }

    std::vector<EffectLight> HeroShots::getLights() const
    {
        std::vector<EffectLight> lights;
        for ( const Shot & shot : _shots ) {
            if ( shot.delay > 0 || ( shot.isArrow && shot.element == Element::PHYSICAL ) ) {
                continue;
            }
            const uint32_t color = getColors( shot.element, shot.isArrow ).middle;
            const auto getPart = [color]( const uint32_t shift ) { return static_cast<float>( ( color >> shift ) & 255U ) / 255.0F * 0.95F; };
            lights.push_back( { shot.x, shot.y, 130, getPart( 16 ), getPart( 8 ), getPart( 0 ) } );
        }
        return lights;
    }
}
