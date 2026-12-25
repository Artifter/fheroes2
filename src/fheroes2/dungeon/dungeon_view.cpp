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

#include "dungeon_view.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "dungeon_menu.h"
#include "game_assets.h"
#include "image.h"
#include "monster_info.h"

namespace
{
    constexpr int32_t tileSize{ 48 };
}

namespace Dungeon
{
    struct View::Data
    {
        explicit Data( World & world_ )
            : world( world_ )
        {
            // Do nothing.
        }

        World & world;
        double cameraX{ 0 };
        double cameraY{ 0 };
        bool isCameraReady{ false };
        int32_t left{ 0 };
        int32_t top{ 0 };
    };

    View::View( World & world )
        : _data( std::make_unique<Data>( world ) )
    {
        // Do nothing.
    }

    View::~View() = default;

    void View::onNewFloor()
    {
        _data->isCameraReady = false;
    }

    void View::addEvents( const std::vector<Event> & events )
    {
        for ( const Event & event : events ) {
            playEventSound( event, _data->world );
        }
    }

    bool View::isBusy() const
    {
        return false;
    }

    void View::skip()
    {
        // Do nothing.
    }

    void View::draw( fheroes2::Image & canvas, const int32_t /* scale */, const double deltaTime )
    {
        Data & data = *_data;
        World & world = data.world;

        const double targetX = world.hero.pos.x * tileSize + tileSize / 2;
        const double targetY = world.hero.pos.y * tileSize + tileSize / 2;
        const double speed = data.isCameraReady ? 1.0 - std::exp( -deltaTime / 90.0 ) : 1.0;
        data.cameraX += ( targetX - data.cameraX ) * speed;
        data.cameraY += ( targetY - data.cameraY ) * speed;
        data.isCameraReady = true;
        data.left = static_cast<int32_t>( data.cameraX ) - canvas.width() / 2;
        data.top = static_cast<int32_t>( data.cameraY ) - canvas.height() / 2;

        canvas.fill( 0 );

        for ( int32_t y = 0; y < world.floor.height; ++y ) {
            for ( int32_t x = 0; x < world.floor.width; ++x ) {
                const Pos pos{ x, y };
                const Cell & cell = world.floor.at( pos );
                if ( !cell.isExplored ) {
                    continue;
                }

                int32_t color = 24;
                switch ( cell.type ) {
                case TileType::NOTHING:
                    continue;
                case TileType::WALL:
                    color = 14;
                    break;
                case TileType::CRACKED_WALL:
                    color = 18;
                    break;
                case TileType::DOORWAY:
                    color = 50;
                    break;
                case TileType::CLOSED_BARS:
                    color = 57;
                    break;
                case TileType::LOCKED_DOOR:
                    color = 118;
                    break;
                case TileType::STAIRS:
                    color = 90;
                    break;
                case TileType::CHASM:
                    color = 34;
                    break;
                case TileType::SPIKES:
                    color = world.areSpikesUp( pos ) ? 187 : 178;
                    break;
                case TileType::WATER:
                    color = 70;
                    break;
                default:
                    break;
                }

                if ( cell.fire > 0 ) {
                    color = 206;
                }

                if ( !cell.isVisible ) {
                    color = std::min( color + 4, 245 );
                }

                fheroes2::Fill( canvas, x * tileSize - data.left, y * tileSize - data.top, tileSize - 1, tileSize - 1, static_cast<uint8_t>( color ) );
                if ( cell.torch == WallTorch::BURNING ) {
                    fheroes2::Fill( canvas, x * tileSize - data.left + 18, y * tileSize - data.top + 18, 12, 12, 115 );
                }
            }
        }

        const auto mark = [&canvas, &data, &world]( const Pos & pos, const int32_t size, const uint8_t color ) {
            if ( world.floor.at( pos ).isVisible ) {
                fheroes2::Fill( canvas, ( pos.x * tileSize ) + ( tileSize - size ) / 2 - data.left, ( pos.y * tileSize ) + ( tileSize - size ) / 2 - data.top, size, size,
                                color );
            }
        };

        for ( const Actor & enemy : world.enemies ) {
            if ( enemy.isAlive() && enemy.intent.type == IntentType::ATTACK ) {
                for ( const Pos & pos : enemy.intent.tiles ) {
                    mark( pos, 40, 184 );
                }
            }
        }

        for ( const Pickup & pickup : world.floor.pickups ) {
            mark( pickup.pos, 16, pickup.type == PickupType::ARTIFACT ? 135 : 114 );
        }

        for ( const Bomb & bomb : world.bombs ) {
            mark( bomb.pos, 20, 36 );
        }

        std::vector<const Actor *> actors{ &world.hero };
        for ( const Actor & enemy : world.enemies ) {
            if ( enemy.isAlive() && world.floor.at( enemy.pos ).isVisible ) {
                actors.push_back( &enemy );
            }
        }

        std::stable_sort( actors.begin(), actors.end(), []( const Actor * first, const Actor * second ) { return first->pos.y < second->pos.y; } );

        for ( const Actor * actor : actors ) {
            const fheroes2::Sprite & sprite = Assets::getImage( fheroes2::getMonsterData( actor->monsterId ).icnId, 1 );
            const fheroes2::Point center = getTileCenter( actor->pos );
            fheroes2::Blit( sprite, canvas, center.x - sprite.width() / 2, center.y + 14 + sprite.y(), actor->facing.x < 0 );
        }
    }

    fheroes2::Point View::getTileCenter( const Pos & pos ) const
    {
        return { pos.x * tileSize + tileSize / 2 - _data->left, pos.y * tileSize + tileSize / 2 - _data->top };
    }

    Pos View::getTileAt( const fheroes2::Point & point ) const
    {
        const auto getTile = []( const int32_t value ) { return value >= 0 ? value / tileSize : ( value + 1 ) / tileSize - 1; };
        return { getTile( point.x + _data->left ), getTile( point.y + _data->top ) };
    }
}
