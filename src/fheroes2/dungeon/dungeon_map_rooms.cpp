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

#include "dungeon_map_rooms.h"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "dungeon_enemies.h"
#include "dungeon_items.h"
#include "rand.h"
#include "translations.h"

namespace
{
    using namespace Dungeon;

    // Only one of the artifacts from the melting pot can be taken.
    constexpr int32_t forgeGroup{ 2000 };

    constexpr int32_t bloodPrice{ 2 };

    int32_t getIdolPrice( const World & world )
    {
        return 8 + world.depth * 4;
    }

    int32_t getShieldPower( const World & world )
    {
        return 5 + world.depth;
    }

    std::string replaceTag( std::string text, const std::string & tag, const std::string & value )
    {
        const size_t position = text.find( tag );
        return position == std::string::npos ? text : text.replace( position, tag.size(), value );
    }

    // Indices of the artifacts which are going to be melted: the last two common ones. There can be less than two of them.
    std::vector<size_t> getItemsToMelt( const World & world )
    {
        std::vector<size_t> result;
        for ( size_t i = world.items.size(); i > 0 && result.size() < 2; --i ) {
            if ( getItem( world.items[i - 1].itemId ).rarity == Rarity::COMMON ) {
                result.push_back( i - 1 );
            }
        }

        return result;
    }

    void removeFixture( World & world, const Pos & pos )
    {
        std::vector<Fixture> & fixtures = world.floor.fixtures;
        fixtures.erase( std::remove_if( fixtures.begin(), fixtures.end(), [&pos]( const Fixture & fixture ) { return fixture.pos == pos; } ), fixtures.end() );
        world.floor.at( pos ).type = TileType::FLOOR;
    }

    // It must not appear under the hero: he would not notice it.
    void dropPickup( World & world, Pickup pickup, const Pos & center )
    {
        const auto isSuitable = [&world, &center]( const Pos & pos ) {
            return world.floor.at( pos ).type == TileType::FLOOR && world.getActorAt( pos ) == nullptr && world.hasLineOfSight( center, pos )
                   && std::none_of( world.floor.pickups.begin(), world.floor.pickups.end(), [&pos]( const Pickup & other ) { return other.pos == pos; } );
        };

        std::vector<Pos> places;
        for ( int32_t range = 1; range <= 2 && places.empty(); ++range ) {
            for ( int32_t y = center.y - range; y <= center.y + range; ++y ) {
                for ( int32_t x = center.x - range; x <= center.x + range; ++x ) {
                    if ( isSuitable( { x, y } ) ) {
                        places.push_back( { x, y } );
                    }
                }
            }
        }

        pickup.pos = places.empty() ? center : Rand::GetWithGen( places, world.generator() );
        world.addPickup( pickup );
    }

    bool dropArtifact( World & world, const Pos & center, const Rarity rarity, const int32_t group )
    {
        const int32_t itemId = getRandomItem( world, rarity );
        if ( itemId <= 0 ) {
            // The hero has everything.
            world.addGold( 30 * world.depth, center );
            return false;
        }

        dropPickup( world, { PickupType::ARTIFACT, center, 0, itemId, 0, 0, group }, center );
        return true;
    }

    void addShake( World & world, const Pos & pos, const int32_t power )
    {
        Event event;
        event.type = EventType::SHAKE;
        event.to = pos;
        event.value = power;
        world.addEvent( std::move( event ) );
    }

    void explodeSoon( World & world, const Pos & pos, const int32_t turns, const int32_t radius )
    {
        Bomb bomb;
        bomb.pos = pos;
        bomb.turns = turns;
        bomb.radius = radius;
        bomb.damage = 5 + world.depth;
        bomb.isKeg = true;
        world.bombs.push_back( bomb );
    }

    constexpr int32_t wavePeriod{ 12 };

    // Everybody who stands near water is carried away.
    void makeWave( World & world )
    {
        const Pos direction = world.floor.waveDirection;

        std::vector<Actor *> actors;
        for ( Actor & enemy : world.enemies ) {
            if ( enemy.isAlive() && enemy.isAwake ) {
                actors.push_back( &enemy );
            }
        }
        actors.push_back( &world.hero );

        // The first ones make room for the others.
        std::stable_sort( actors.begin(), actors.end(), [&direction]( const Actor * left, const Actor * right ) {
            return left->pos.x * direction.x + left->pos.y * direction.y > right->pos.x * direction.x + right->pos.y * direction.y;
        } );

        addShake( world, world.hero.pos, 6 );

        const auto isWet = [&world]( const Pos & pos ) {
            return world.floor.at( pos ).type == TileType::WATER || std::any_of( directions8.begin(), directions8.end(), [&world, &pos]( const Pos & side ) {
                       return world.floor.isInside( pos + side ) && world.floor.at( pos + side ).type == TileType::WATER;
                   } );
        };

        for ( Actor * actor : actors ) {
            const Pos next = actor->pos + direction;
            const bool isWaterFree = world.floor.at( next ).type == TileType::WATER && world.getActorAt( next ) == nullptr;
            // It is possible to hold on to a wall.
            if ( world.state == RunState::PLAYING && !actor->isFlying && isWet( actor->pos ) && ( isWaterFree || world.isFree( next, *actor ) ) ) {
                world.push( *actor, direction, 2, 1 );
            }
        }
    }

    void updateFloorEvent( World & world )
    {
        Floor & floor = world.floor;
        if ( floor.eventTurns <= 0 ) {
            return;
        }

        --floor.eventTurns;

        if ( floor.event == FloorEvent::GOLD_RUSH ) {
            if ( floor.eventTurns == 30 ) {
                world.addMessage( _( "Hurry up! The gold is melting." ) );
            }
            else if ( floor.eventTurns == 0 ) {
                floor.pickups.erase( std::remove_if( floor.pickups.begin(), floor.pickups.end(), []( const Pickup & pickup ) { return pickup.isMelting; } ),
                                     floor.pickups.end() );
                world.addMessage( _( "The rest of the gold has turned into dust." ) );
            }
        }
        else if ( floor.event == FloorEvent::FLOOD ) {
            if ( floor.eventTurns == 2 ) {
                floor.waveDirection = Rand::GetWithGen( directions4, world.generator() );
                const char * text = floor.waveDirection.x > 0
                                        ? _( "A wave from the left!" )
                                        : ( floor.waveDirection.x < 0 ? _( "A wave from the right!" )
                                                                      : ( floor.waveDirection.y > 0 ? _( "A wave from above!" ) : _( "A wave from below!" ) ) );
                world.addMessage( text );
                world.addFloatingText( world.hero.pos, text );
            }
            else if ( floor.eventTurns == 0 ) {
                makeWave( world );
                floor.eventTurns = wavePeriod;
            }
        }
    }

    bool playWithIdol( World & world, Fixture & idol )
    {
        Pickup game;
        game.goldPrice = getIdolPrice( world );
        const int32_t price = world.getPrice( game );
        if ( world.gold < price ) {
            world.addFloatingText( world.hero.pos, _( "Not enough gold" ) );
            return false;
        }

        world.gold -= price;
        ++idol.value;

        const Pos pos = idol.pos;
        const int32_t roll = world.random( 1, 100 );

        // The idol becomes more generous with every coin, so it is hard to stop.
        if ( roll <= 4 + idol.value * 6 + world.stats.luck / 2 ) {
            world.addFloatingText( pos, _( "Jackpot!" ) );
            addShake( world, pos, 6 );
            removeFixture( world, pos );
            dropArtifact( world, pos, Rarity::COMMON, 0 );
        }
        else if ( roll > 93 ) {
            world.addFloatingText( pos, _( "The idol is angry!" ) );
            removeFixture( world, pos );
            explodeSoon( world, pos, 3, 2 );
        }
        else if ( roll > 78 ) {
            world.addFloatingText( pos, _( "Lucky!" ) );
            world.addGold( price * world.random( 2, 4 ), pos );
        }
        else if ( roll > 55 ) {
            const int32_t kind = world.random( 0, 4 );
            if ( kind == 3 ) {
                dropPickup( world, { PickupType::HEART, pos, 3, 0, 0, 0, 0 }, pos );
            }
            else if ( kind == 4 ) {
                dropPickup( world, { PickupType::OIL, pos, 40, 0, 0, 0, 0 }, pos );
            }
            else {
                dropPickup( world, { PickupType::CONSUMABLE, pos, kind, 0, 0, 0, 0 }, pos );
            }
        }
        else {
            world.addFloatingText( pos, idol.value % 2 == 0 ? _( "Nothing..." ) : _( "Yummy!" ) );
        }

        return true;
    }

    bool openCage( World & world, const Fixture & cage )
    {
        if ( world.keys <= 0 ) {
            world.addMessage( _( "You need a key." ) );
            return false;
        }

        --world.keys;

        Actor prisoner = makeEnemy( cage.value, world.depth );
        prisoner.pos = cage.pos;
        prisoner.isAlly = true;
        prisoner.isAwake = true;
        prisoner.maxHp += prisoner.maxHp / 2;
        prisoner.hp = prisoner.maxHp;

        world.addFloatingText( cage.pos, _( "Free!" ) );
        removeFixture( world, prisoner.pos );
        world.addEnemy( std::move( prisoner ) );
        return true;
    }

    bool readScroll( World & world, const Fixture & scroll )
    {
        const Pos pos = scroll.pos;

        switch ( static_cast<Scroll>( scroll.value ) ) {
        case Scroll::SIGHT:
            for ( Cell & cell : world.floor.cells ) {
                if ( cell.type != TileType::NOTHING ) {
                    cell.isExplored = true;
                }
            }
            world.addFloatingText( world.hero.pos, _( "You see everything!" ) );
            break;
        case Scroll::SHIELD:
            world.shield += getShieldPower( world );
            world.addFloatingText( world.hero.pos, _( "Magic shield!" ) );
            break;
        case Scroll::BLOOD:
            if ( world.hero.maxHp <= bloodPrice + 1 ) {
                world.addFloatingText( world.hero.pos, _( "Not enough health" ) );
                return false;
            }
            ++world.bonusDamage;
            world.sacrificedHealth += bloodPrice;
            world.updateStats();
            world.addFloatingText( world.hero.pos, _( "More damage!" ) );
            break;
        default:
            assert( 0 );
            return false;
        }

        // The others turn into ash.
        const int16_t roomId = world.floor.at( pos ).room;
        std::vector<Pos> scrolls;
        for ( const Fixture & fixture : world.floor.fixtures ) {
            if ( fixture.type == FixtureType::SCROLL && world.floor.at( fixture.pos ).room == roomId ) {
                scrolls.push_back( fixture.pos );
            }
        }

        for ( const Pos & place : scrolls ) {
            removeFixture( world, place );
            if ( place != pos ) {
                world.addFire( place, 2 );
            }
        }

        return true;
    }

    bool meltItems( World & world, Fixture & forge )
    {
        const std::vector<size_t> indices = getItemsToMelt( world );
        if ( indices.size() < 2 ) {
            world.addMessage( _( "You need two common artifacts." ) );
            return false;
        }

        if ( !forge.isAsked ) {
            forge.isAsked = true;
            world.addMessage( _( "Walk into it again to melt them." ) );
            return false;
        }

        const Pos pos = forge.pos;

        // The first index is always bigger.
        for ( const size_t index : indices ) {
            world.items.erase( world.items.begin() + static_cast<ptrdiff_t>( index ) );
        }
        world.updateStats();

        removeFixture( world, pos );
        world.addFire( pos, 3 );
        addShake( world, pos, 8 );

        if ( dropArtifact( world, pos, Rarity::RARE, forgeGroup ) ) {
            dropArtifact( world, pos, Rarity::RARE, forgeGroup );
        }

        return true;
    }
}

namespace Dungeon
{
    const Fixture * getFixture( const Floor & floor, const Pos & pos )
    {
        const auto iter = std::find_if( floor.fixtures.begin(), floor.fixtures.end(), [&pos]( const Fixture & fixture ) { return fixture.pos == pos; } );
        return iter == floor.fixtures.end() ? nullptr : &*iter;
    }

    FixtureInfo getFixtureInfo( const World & world, const Fixture & fixture )
    {
        FixtureInfo info;

        switch ( fixture.type ) {
        case FixtureType::IDOL:
            info.title = _( "Hungry idol" );
            info.text = _( "Feed it with gold. It can give you gold, useful things, an artifact, or it can explode. Every coin makes it kinder." );
            info.goldPrice = getIdolPrice( world );
            break;
        case FixtureType::CAGE:
            info.title = replaceTag( _( "Prisoner: %{name}" ), "%{name}", _( getEnemy( fixture.value ).name ) );
            info.text = world.keys > 0 ? _( "Walk into the cage to open it. The prisoner will fight for you." ) : _( "Find a key. The prisoner will fight for you." );
            break;
        case FixtureType::STATUE:
            info.title = replaceTag( _( "Champion: %{name}" ), "%{name}", _( getEnemy( fixture.value ).name ) );
            info.text = _( "It is made of stone. Take an artifact here and it comes to life." );
            break;
        case FixtureType::SCROLL:
            switch ( static_cast<Scroll>( fixture.value ) ) {
            case Scroll::SIGHT:
                info.title = _( "Scroll of Sight" );
                info.text = _( "Shows the whole floor with all its secrets." );
                break;
            case Scroll::SHIELD:
                info.title = _( "Scroll of Shield" );
                info.text = replaceTag( _( "Absorbs the next %{count} damage." ), "%{count}", std::to_string( getShieldPower( world ) ) );
                break;
            default:
                info.title = _( "Scroll of Blood" );
                info.text = replaceTag( _( "+1 damage forever, but -%{count} max health." ), "%{count}", std::to_string( bloodPrice ) );
                break;
            }
            info.text += ' ';
            info.text += _( "You can read only one." );
            break;
        case FixtureType::FORGE: {
            info.title = _( "Melting pot" );
            const std::vector<size_t> indices = getItemsToMelt( world );
            if ( indices.size() < 2 ) {
                info.text = _( "Bring two common artifacts and take a rare one." );
                break;
            }
            info.text = replaceTag( replaceTag( _( "Melts %{first} and %{second}. You choose one of two rare artifacts instead." ), "%{first}",
                                                _( getItem( world.items[indices[1]].itemId ).name ) ),
                                    "%{second}", _( getItem( world.items[indices[0]].itemId ).name ) );
            break;
        }
        case FixtureType::POWDER_KEG:
            info.title = _( "Powder keg" );
            info.text = _( "Walk into it to light the fuse, then run! Fire and explosions light it as well." );
            break;
        default:
            assert( 0 );
            break;
        }

        return info;
    }

    bool useFixture( World & world, const Pos & pos )
    {
        const auto iter = std::find_if( world.floor.fixtures.begin(), world.floor.fixtures.end(), [&pos]( const Fixture & fixture ) { return fixture.pos == pos; } );
        if ( iter == world.floor.fixtures.end() ) {
            assert( 0 );
            return false;
        }

        switch ( iter->type ) {
        case FixtureType::IDOL:
            return playWithIdol( world, *iter );
        case FixtureType::CAGE:
            return openCage( world, *iter );
        case FixtureType::STATUE:
            world.addMessage( _( "It is only a statue. For now." ) );
            return false;
        case FixtureType::SCROLL:
            return readScroll( world, *iter );
        case FixtureType::FORGE:
            return meltItems( world, *iter );
        case FixtureType::POWDER_KEG:
            // The current turn is also counted.
            igniteKeg( world, pos, 3 );
            return true;
        default:
            assert( 0 );
            return false;
        }
    }

    void igniteKeg( World & world, const Pos & pos, const int32_t turns )
    {
        const Fixture * fixture = getFixture( world.floor, pos );
        if ( fixture == nullptr || fixture->type != FixtureType::POWDER_KEG ) {
            return;
        }

        removeFixture( world, pos );
        explodeSoon( world, pos, turns, 1 );
    }

    void announceRoom( World & world, const Room & room )
    {
        switch ( room.type ) {
        case RoomType::GAMBLING:
            world.addBanner( _( "Hungry idol" ), _( "It eats gold. Sometimes it gives something back." ), false );
            break;
        case RoomType::CURSE:
            world.addBanner( _( "Cursed chest" ), _( "A rare artifact, but everybody will come for you!" ), true );
            break;
        case RoomType::PRISON:
            world.addBanner( _( "Prison" ), _( "Two prisoners and only one key. Who is going to help you?" ), false );
            break;
        case RoomType::DUEL:
            world.addBanner( _( "Hall of the Champion" ), _( "Take an artifact and the statue comes to life." ), true );
            break;
        case RoomType::CRUMBLING:
            world.addBanner( _( "Crumbling floor" ), _( "It breaks behind you. Choose your way!" ), false );
            break;
        case RoomType::LIBRARY:
            world.addBanner( _( "Library" ), _( "Three scrolls, but you can read only one." ), false );
            break;
        case RoomType::FORGE:
            world.addBanner( _( "Melting pot" ), _( "Two common artifacts for a rare one." ), false );
            break;
        default:
            break;
        }
    }

    void announceFloorEvent( World & world )
    {
        switch ( world.floor.event ) {
        case FloorEvent::DARKNESS:
            world.addBanner( _( "Darkness" ), _( "Your torch is weak here, but the treasures are better." ), true );
            break;
        case FloorEvent::FLOOD:
            world.addBanner( _( "Flood" ), _( "Waves carry away everybody who stands near water." ), true );
            break;
        case FloorEvent::INVASION:
            world.addBanner( _( "Invasion" ), _( "Strangers have come from another part of the dungeon." ), true );
            break;
        case FloorEvent::GOLD_RUSH:
            world.addBanner( _( "Gold rush" ), _( "Take as much as you can before the gold melts!" ), false );
            break;
        default:
            break;
        }
    }

    void wakeEverybody( World & world, const Pos & chest )
    {
        world.addFloatingText( chest, _( "The curse!" ) );
        world.addMessage( _( "Everybody on this floor is coming for you!" ) );
        addShake( world, chest, 12 );

        for ( Actor & enemy : world.enemies ) {
            if ( !enemy.isBoss ) {
                enemy.isAwake = true;
            }
        }

        // Somebody has to come even if the floor is empty.
        std::vector<Pos> places;
        const int16_t roomId = world.floor.at( chest ).room;
        if ( roomId >= 0 ) {
            const Room & room = world.floor.rooms[static_cast<size_t>( roomId )];
            for ( int32_t y = room.y; y < room.y + room.height; ++y ) {
                for ( int32_t x = room.x; x < room.x + room.width; ++x ) {
                    if ( world.floor.at( { x, y } ).type == TileType::FLOOR && getDistance( { x, y }, world.hero.pos ) >= 3 ) {
                        places.push_back( { x, y } );
                    }
                }
            }
        }

        if ( !places.empty() ) {
            Rand::ShuffleWithGen( places, world.generator() );
            const std::vector<int32_t> group = getRandomGroup( world, 2 + world.depth * 2 );
            for ( size_t i = 0; i < group.size(); ++i ) {
                world.spawnEnemy( group[i], places[i % places.size()] );
            }
        }

        dropArtifact( world, chest, Rarity::RARE, 0 );
    }

    void startDuel( World & world )
    {
        const int16_t roomId = world.floor.at( world.hero.pos ).room;
        if ( roomId < 0 || world.floor.rooms[static_cast<size_t>( roomId )].type != RoomType::DUEL ) {
            return;
        }

        Room & room = world.floor.rooms[static_cast<size_t>( roomId )];

        std::vector<Fixture> statues;
        for ( const Fixture & fixture : world.floor.fixtures ) {
            if ( fixture.type == FixtureType::STATUE && room.contains( fixture.pos ) ) {
                statues.push_back( fixture );
            }
        }

        for ( const Fixture & statue : statues ) {
            Actor champion = makeEnemy( statue.value, world.depth );
            makeElite( champion );
            champion.maxHp += champion.maxHp * 2 / 3;
            champion.hp = champion.maxHp;
            champion.pos = statue.pos;
            champion.isAwake = true;
            // The stone falls off.
            champion[Status::STUN] = 1;

            removeFixture( world, statue.pos );
            world.addEnemy( std::move( champion ) );
            world.addFloatingText( statue.pos, _( "It is alive!" ) );
            addShake( world, statue.pos, 10 );

            room.isCleared = false;
        }

        if ( !room.isCleared ) {
            world.setDoors( room, true );
        }
    }

    void updateHazards( World & world )
    {
        Floor & floor = world.floor;

        for ( int32_t y = 0; y < floor.height; ++y ) {
            for ( int32_t x = 0; x < floor.width; ++x ) {
                const Pos pos{ x, y };
                Cell & cell = floor.at( pos );
                if ( cell.type != TileType::CRUMBLING || cell.variant != 1 || world.getActorAt( pos ) != nullptr ) {
                    continue;
                }

                cell.type = TileType::CHASM;
                floor.pickups.erase( std::remove_if( floor.pickups.begin(), floor.pickups.end(), [&pos]( const Pickup & pickup ) { return pickup.pos == pos; } ),
                                     floor.pickups.end() );

                Event event;
                event.type = EventType::WALL_BROKEN;
                event.to = pos;
                event.flag = true;
                world.addEvent( std::move( event ) );
            }
        }

        std::vector<Pos> kegs;
        for ( const Fixture & fixture : floor.fixtures ) {
            if ( fixture.type != FixtureType::POWDER_KEG ) {
                continue;
            }

            if ( std::any_of( directions4.begin(), directions4.end(), [&floor, &fixture]( const Pos & direction ) {
                     const uint8_t fire = floor.at( fixture.pos + direction ).fire;
                     return fire > 0 && fire != eternalFire;
                 } ) ) {
                kegs.push_back( fixture.pos );
            }
        }

        for ( const Pos & pos : kegs ) {
            igniteKeg( world, pos, 2 );
        }

        updateFloorEvent( world );
    }
}
