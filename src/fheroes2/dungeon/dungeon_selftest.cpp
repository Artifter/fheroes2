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

#include "dungeon_selftest.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <memory>
#include <optional>

#include "dungeon_enemies.h"
#include "dungeon_heroes.h"
#include "dungeon_items.h"
#include "dungeon_map.h"
#include "dungeon_save.h"
#include "rand.h"
#include "system.h"

namespace
{
    using namespace Dungeon;

    std::string toText( const Pos & pos )
    {
        return std::to_string( pos.x ) + ':' + std::to_string( pos.y );
    }

    bool isHardTile( const TileType type )
    {
        return type == TileType::WALL || type == TileType::CRACKED_WALL || type == TileType::NOTHING || type == TileType::OBJECT || type == TileType::LOCKED_DOOR
               || type == TileType::CLOSED_BARS;
    }

    // The whole turn: the hero acts and all others answer. In the real time the clock does this.
    void makeTurn( World & world, Action action, const bool isRealTime )
    {
        action.isFree = isRealTime;
        world.act( action );
        for ( int32_t group = 0; isRealTime && group < clockGroupCount; ++group ) {
            world.act( { ActionType::CLOCK, {}, group } );
        }
    }

    // Somebody who plays badly but does everything.
    Action getRandomAction( World & world, Rand::PCG32 & generator )
    {
        const auto random = [&generator]( const uint32_t max ) { return Rand::uniformIntDistribution( 0, max, generator ); };

        const uint32_t choice = random( 99 );
        if ( choice < 6 ) {
            return { ActionType::ABILITY, directions4[random( 3 )], 0 };
        }
        if ( choice < 10 ) {
            return { ActionType::USE, {}, static_cast<int32_t>( random( 2 ) ) };
        }
        if ( choice < 14 ) {
            return { ActionType::WAIT, {}, 0 };
        }
        if ( choice < 60 ) {
            const int32_t reach = std::max( { 1, world.stats.reach, world.stats.shootingRange } );
            for ( const Pos & direction : directions4 ) {
                const Actor * enemy = world.findTarget( world.hero.pos, direction, reach, true );
                if ( enemy != nullptr && world.floor.at( enemy->pos ).isVisible ) {
                    return { ActionType::MOVE, direction, 0 };
                }
            }
        }

        return { ActionType::MOVE, directions4[random( 3 )], choice % 2 == 0 ? onlyWalk : 0 };
    }

    // Goes to enemies and then to the stairs.
    Action getUsefulAction( World & world, Rand::PCG32 & generator )
    {
        const Action action = getRandomAction( world, generator );
        if ( Rand::uniformIntDistribution( 0, 99, generator ) < 45 ) {
            return action;
        }

        Pos target = world.floor.stairs;
        const Actor * enemy = world.getNearestEnemy( world.hero.pos, 9 );
        if ( enemy != nullptr ) {
            target = enemy->pos;
        }
        else if ( world.floor.at( target ).type != TileType::STAIRS ) {
            // The stairs appear when the boss is dead.
            for ( const Room & room : world.floor.rooms ) {
                if ( room.type == RoomType::BOSS ) {
                    target = { room.x + room.width / 2, room.y + room.height / 2 };
                }
            }
        }

        const Pos direction = world.getStepTowards( world.hero, target );
        return direction == Pos{} ? action : Action{ ActionType::MOVE, direction, 0 };
    }

    const char * getHeroName( const HeroType type )
    {
        return getHero( type ).name;
    }
}

namespace Dungeon
{
    void makeTestRoom( World & world, const int32_t width, const int32_t height )
    {
        world.enemies.clear();
        world.bombs.clear();
        world.finishChanges();
        world.enemies.clear();

        Floor floor;
        floor.width = width + 2;
        floor.height = height + 2;
        floor.theme = getTheme( world.depth );
        floor.enemyTheme = floor.theme;
        floor.cells.resize( static_cast<size_t>( floor.width ) * floor.height );
        floor.start = { 1 + width / 2, 1 + height / 2 };
        floor.stairs = { -1, -1 };

        for ( int32_t y = 0; y < floor.height; ++y ) {
            for ( int32_t x = 0; x < floor.width; ++x ) {
                Cell & cell = floor.at( { x, y } );
                const bool isBorder = x == 0 || y == 0 || x == floor.width - 1 || y == floor.height - 1;
                cell.type = isBorder ? TileType::WALL : TileType::FLOOR;
                cell.room = isBorder ? int16_t{ -1 } : int16_t{ 0 };
                cell.torch = y == 0 && x % 4 == 2 ? WallTorch::BURNING : WallTorch::NONE;
                cell.isExplored = true;
            }
        }

        Room room;
        room.x = 1;
        room.y = 1;
        room.width = width;
        room.height = height;
        room.isEntered = true;
        room.isCleared = true;
        floor.rooms.push_back( room );

        world.floor = std::move( floor );
        world.hero.pos = world.floor.start;
        world.hero.statuses = {};
        world.torch = maxTorch;
        world.finishChanges();
    }

    SelfTest::SelfTest( const uint32_t seed )
        : _seed( seed )
    {
        _parts.push_back( { "Floors", 60, [this]( const int32_t index ) { _testFloors( index ); } } );
        _parts.push_back( { "Enemies", static_cast<int32_t>( getEnemies().size() ) * 2, [this]( const int32_t index ) { _testEnemy( index ); } } );
        _parts.push_back( { "Artifacts", static_cast<int32_t>( getItems().size() ), [this]( const int32_t index ) { _testItem( index ); } } );
        _parts.push_back( { "Abilities", static_cast<int32_t>( HeroType::COUNT ), [this]( const int32_t index ) { _testAbility( index ); } } );
        _parts.push_back( { "Saved runs", static_cast<int32_t>( HeroType::COUNT ) * 2, [this]( const int32_t index ) { _testSave( index ); } } );
        _parts.push_back( { "Random games", 48, [this]( const int32_t index ) { _testRun( index ); } } );
    }

    double SelfTest::getProgress() const
    {
        if ( _part >= _parts.size() ) {
            return 1;
        }

        return ( static_cast<double>( _part ) + static_cast<double>( _index ) / std::max( _parts[_part].count, 1 ) ) / static_cast<double>( _parts.size() );
    }

    bool SelfTest::step()
    {
        if ( _part >= _parts.size() ) {
            return false;
        }

        const Part & part = _parts[_part];
        part.check( _index );
        ++_index;
        if ( _index < part.count ) {
            return true;
        }

        std::string line = part.name + ": " + std::to_string( part.count ) + " tests, ";
        line += _failures.empty() ? "all right." : std::to_string( _failures.size() ) + " different PROBLEMS:";
        _report.push_back( std::move( line ) );

        constexpr size_t maxLines{ 25 };
        size_t count = 0;
        for ( const auto & [text, details] : _failures ) {
            ++_failureCount;
            ++count;
            if ( count <= maxLines ) {
                _report.push_back( "  FAILED " + std::to_string( details.first ) + "x: " + text + " First time: " + details.second );
            }
        }
        if ( count > maxLines ) {
            _report.push_back( "  ... and " + std::to_string( count - maxLines ) + " more." );
        }

        _failures.clear();
        _index = 0;
        ++_part;

        if ( _part >= _parts.size() ) {
            _report.push_back( _failureCount == 0 ? "Everything works." : "Problems found: " + std::to_string( _failureCount ) + "." );
            return false;
        }
        return true;
    }

    void SelfTest::_fail( const std::string & text, const std::string & place )
    {
        std::pair<int32_t, std::string> & failure = _failures[text];
        ++failure.first;
        if ( failure.first == 1 ) {
            failure.second = place;
        }
    }

    void SelfTest::_checkWorld( World & world, const std::string & place )
    {
        const auto check = [this, &world, &place]( const bool isGood, const std::string & text ) {
            if ( !isGood ) {
                _fail( text, place + ", floor " + std::to_string( world.depth ) + ", turn " + std::to_string( world.run.turns ) + '.' );
            }
        };

        const Actor & hero = world.hero;
        const bool isPlaying = world.state == RunState::PLAYING;
        check( hero.hp <= hero.maxHp && hero.maxHp > 0, "The hero has more health than possible." );
        check( hero.isAlive() == ( world.state != RunState::DEAD ), "The hero is dead but the game goes on, or the other way round." );
        check( world.floor.isInside( hero.pos ), "The hero is outside of the floor." );
        check( !isPlaying || !isHardTile( world.floor.at( hero.pos ).type ), "The hero is inside of a wall." );
        check( !isPlaying || hero.isFlying || world.floor.at( hero.pos ).type != TileType::CHASM, "The hero hangs over a chasm." );
        check( world.gold >= 0 && world.keys >= 0 && world.shield >= 0 && world.abilityCooldown >= 0, "Gold, keys, the shield or the ability are below zero." );
        check( world.torch >= 0 && world.torch <= maxTorch, "The torch has a wrong value." );
        check( std::all_of( world.consumables.begin(), world.consumables.end(), []( const int32_t count ) { return count >= 0 && count <= 9; } ),
               "A wrong number of potions, bombs or crystals." );

        for ( size_t i = 0; i < world.enemies.size(); ++i ) {
            const Actor & enemy = world.enemies[i];
            const std::string name = getEnemy( enemy.kind ).name;
            const TileType type = world.floor.at( enemy.pos ).type;

            check( enemy.isAlive(), name + ": the dead one is still here." );
            check( enemy.hp <= enemy.maxHp, name + " has more health than possible." );
            check( world.floor.isInside( enemy.pos ), name + " is outside of the floor." );
            check( enemy.isGhost || !isHardTile( type ), name + " is inside of a wall." );
            check( enemy.isFlying || enemy.isGhost || type != TileType::CHASM, name + " hangs over a chasm." );
            check( enemy.pos != hero.pos || !isPlaying, name + " and the hero are at the same place." );
            for ( size_t k = i + 1; k < world.enemies.size(); ++k ) {
                check( world.enemies[k].id != enemy.id, name + ": two creatures have the same number." );
                check( world.enemies[k].pos != enemy.pos, name + " and " + getEnemy( world.enemies[k].kind ).name + " are at the same place." );
            }
            check( enemy.intent.damage >= 0, name + " is going to heal with its attack." );
            check( enemy.intent.type != IntentType::ATTACK || !enemy.intent.tiles.empty(), name + " attacks nothing." );
            check( std::all_of( enemy.intent.tiles.begin(), enemy.intent.tiles.end(), [&world]( const Pos & pos ) { return world.floor.isInside( pos ); } ),
                   name + " attacks tiles outside of the floor." );
        }

        for ( const Pickup & pickup : world.floor.pickups ) {
            const TileType type = world.floor.at( pickup.pos ).type;
            // Bars can be closed over it, but they will open again.
            check( !isHardTile( type ) || type == TileType::CLOSED_BARS, "Something lies inside of a wall." );
            check( pickup.type != PickupType::ARTIFACT || ( pickup.itemId > 0 && pickup.itemId <= static_cast<int32_t>( getItems().size() ) ), "An unknown artifact." );
        }
        for ( const Fixture & fixture : world.floor.fixtures ) {
            check( world.floor.at( fixture.pos ).type == TileType::OBJECT, "An altar, a keg or something like this stands at a wrong tile." );
        }

        // The events are not needed anymore.
        world.takeEvents();
    }

    void SelfTest::_checkFloor( World & world, const std::string & place )
    {
        const Floor & floor = world.floor;
        const auto check = [this, &world, &place]( const bool isGood, const std::string & text ) {
            if ( !isGood ) {
                _fail( text, place + ", floor " + std::to_string( world.depth ) + '.' );
            }
        };

        // All tiles where a hero without wings can get.
        Actor walker = world.hero;
        walker.isFlying = false;
        const auto explore = [&floor, &world, &walker]( const bool isEverythingOpen, const bool isPainAllowed ) {
            std::vector<uint8_t> isReached( floor.cells.size(), 0 );
            const auto getIndex = [&floor]( const Pos & pos ) { return static_cast<size_t>( pos.y ) * floor.width + pos.x; };
            std::vector<Pos> queue{ floor.start };
            isReached[getIndex( floor.start )] = 1;
            for ( size_t i = 0; i < queue.size(); ++i ) {
                for ( const Pos & direction : directions4 ) {
                    const Pos next = queue[i] + direction;
                    const Cell & cell = floor.at( next );
                    if ( !floor.isInside( next ) || isReached[getIndex( next )] != 0 || cell.type == TileType::NOTHING || cell.type == TileType::WALL
                         || cell.type == TileType::OBJECT || cell.type == TileType::CHASM || cell.type == TileType::CLOSED_BARS ) {
                        continue;
                    }
                    if ( cell.type == TileType::WATER && !world.isPassable( next, walker ) ) {
                        continue;
                    }
                    if ( !isEverythingOpen && ( cell.type == TileType::LOCKED_DOOR || cell.type == TileType::CRACKED_WALL ) ) {
                        continue;
                    }
                    if ( !isPainAllowed && ( ( cell.type == TileType::SPIKES && cell.variant == 0 ) || cell.fire == eternalFire ) ) {
                        continue;
                    }
                    isReached[getIndex( next )] = 1;
                    // Nobody goes through the stairs.
                    if ( cell.type != TileType::STAIRS ) {
                        queue.push_back( next );
                    }
                }
            }
            return [isReached, &floor]( const Pos & pos ) { return floor.isInside( pos ) && isReached[static_cast<size_t>( pos.y ) * floor.width + pos.x] != 0; };
        };

        const auto isReachedSafely = explore( false, false );
        const auto isReached = explore( false, true );
        const auto isReachedWithKeys = explore( true, true );

        check( !isHardTile( floor.at( floor.start ).type ), "The start is inside of a wall." );

        const bool isBossFloor = getBossKind( world.depth ) >= 0;
        if ( !isBossFloor ) {
            check( floor.at( floor.stairs ).type == TileType::STAIRS, "There are no stairs." );
            check( isReached( floor.stairs ), "There is no way to the stairs." );
            check( isReachedSafely( floor.stairs ), "There is no way to the stairs without pain." );
        }
        check( isBossFloor == std::any_of( world.enemies.begin(), world.enemies.end(), []( const Actor & enemy ) { return enemy.isBoss; } ),
               "A floor without its boss, or a boss at a wrong floor." );

        int32_t lockedDoors = 0;
        for ( const Cell & cell : floor.cells ) {
            lockedDoors += cell.type == TileType::LOCKED_DOOR ? 1 : 0;
        }
        int32_t keys = 0;

        for ( const Pickup & pickup : floor.pickups ) {
            check( isReachedWithKeys( pickup.pos ), "There is no way to a thing on the floor." );
            keys += pickup.type == PickupType::KEY && isReached( pickup.pos ) ? pickup.value : 0;
        }
        check( keys >= lockedDoors, "There are not enough keys for all doors." );

        for ( const Room & room : floor.rooms ) {
            const bool isHidden = room.type == RoomType::VAULT || room.type == RoomType::SECRET;
            bool isRoomReached = false;
            for ( int32_t y = room.y; y < room.y + room.height; ++y ) {
                for ( int32_t x = room.x; x < room.x + room.width; ++x ) {
                    isRoomReached = isRoomReached || ( isHidden ? isReachedWithKeys( { x, y } ) : isReached( { x, y } ) );
                }
            }
            check( isRoomReached, "There is no way to the room of the type " + std::to_string( static_cast<int32_t>( room.type ) ) + '.' );
            check( isHidden || std::none_of( room.doors.begin(), room.doors.end(), [&floor]( const Pos & pos ) { return floor.at( pos ).type == TileType::WALL; } ),
                   "A door inside of a wall." );
        }

        for ( const Actor & enemy : world.enemies ) {
            check( enemy.isFlying || enemy.isGhost || isReachedWithKeys( enemy.pos ),
                   std::string( "Nobody can reach this enemy: " ) + getEnemy( enemy.kind ).name + '.' );
            check( getRange( enemy.pos, floor.start ) > 2 || enemy.isAlly, "An enemy is too close to the start." );
        }
    }

    void SelfTest::_testFloors( const int32_t index )
    {
        World world( static_cast<HeroType>( index % static_cast<int32_t>( HeroType::COUNT ) ), _seed + static_cast<uint32_t>( index ) );
        const std::string place = "seed " + std::to_string( _seed + static_cast<uint32_t>( index ) );
        for ( int32_t depth = 1; depth <= floorCount; ++depth ) {
            if ( depth > 1 ) {
                world.goToFloor( depth );
            }
            _checkFloor( world, place );
            _checkWorld( world, place );
        }
    }

    // Everybody fights with a hero who walks here and there and cannot die.
    void SelfTest::_testEnemy( const int32_t index )
    {
        const int32_t kind = index / 2;
        const bool isRealTime = index % 2 != 0;
        const EnemyInfo & info = getEnemy( kind );
        const std::string name = info.name;
        const uint32_t seed = _seed + static_cast<uint32_t>( index );
        Rand::PCG32 generator( seed );

        World world( HeroType::PIKEMAN, seed );
        world.cheats.isImmortal = true;

        bool isAttacking = false;
        bool isMoving = false;
        bool isHeroHurt = false;

        const auto look = [&world, &isAttacking, &isMoving, &isHeroHurt]() {
            for ( const Event & event : world.takeEvents() ) {
                isMoving = isMoving || ( event.type == EventType::MOVE && event.actorId != heroId );
                isHeroHurt = isHeroHurt || ( ( event.type == EventType::HIT || event.type == EventType::DODGE ) && event.actorId == heroId );
            }
            for ( const Actor & enemy : world.enemies ) {
                isAttacking = isAttacking || enemy.intent.type == IntentType::ATTACK || enemy.intent.type == IntentType::SPECIAL;
            }
        };

        for ( int32_t traitId = 0; traitId <= ( info.isBoss ? 0 : static_cast<int32_t>( Trait::BLINKING ) ); ++traitId ) {
            for ( const int32_t depth : { 1, 3, 6 } ) {
                world.goToFloor( depth );
                makeTestRoom( world, 13, 11 );
                for ( const Pos & pos : { Pos{ 4, 4 }, Pos{ 10, 4 }, Pos{ 4, 8 }, Pos{ 10, 8 } } ) {
                    world.floor.at( pos ).type = TileType::WALL;
                }
                world.floor.at( { 2, 10 } ).type = depth < floorCount ? TileType::CHASM : TileType::SPIKES;

                Actor enemy = makeEnemy( kind, depth );
                enemy.isAwake = true;
                enemy.pos = { 11, 6 };
                if ( traitId > 0 ) {
                    makeElite( enemy );
                    enemy.trait = static_cast<Trait>( traitId );
                }
                world.addEnemy( enemy );
                world.finishChanges();

                const std::string place = name + ", trait " + std::to_string( traitId ) + ( isRealTime ? ", real time" : ", turns" );
                const int32_t turns = info.isBoss ? 160 : 45;
                for ( int32_t turn = 0; turn < turns && world.state == RunState::PLAYING; ++turn ) {
                    const Action action{ ActionType::MOVE, directions4[Rand::uniformIntDistribution( 0, 3, generator )], onlyWalk };
                    // It has enough time to show everything.
                    makeTurn( world, turn % 3 != 0 ? Action{ ActionType::WAIT, {}, 0 } : action, isRealTime );
                    look();
                    _checkWorld( world, place );
                }

                // The end of it, together with the last will.
                world.cheats.isOneHitKill = true;
                for ( Actor & other : world.enemies ) {
                    Damage damage;
                    damage.sourceId = heroId;
                    damage.element = static_cast<Element>( Rand::uniformIntDistribution( 0, 5, generator ) );
                    damage.direction = { 1, 0 };
                    if ( World::isHostile( other ) && ( damage.element != Element::FIRE || !other.isFireproof ) ) {
                        world.hurt( other, damage );
                        if ( other.isAlive() ) {
                            _fail( name + " cannot die.", place );
                        }
                    }
                }
                world.cheats.isOneHitKill = false;
                world.finishChanges();
                for ( int32_t turn = 0; turn < 4; ++turn ) {
                    makeTurn( world, { ActionType::WAIT, {}, 0 }, isRealTime );
                    _checkWorld( world, place );
                }
            }
        }

        const std::string place = isRealTime ? "real time." : "turns.";
        if ( !isMoving && !isAttacking ) {
            _fail( name + " does nothing.", place );
        }
        else if ( !isAttacking ) {
            _fail( name + " never attacks.", place );
        }
        else if ( info.damage > 0 && !isHeroHurt ) {
            _fail( name + " never hurts the hero.", place );
        }
    }

    // The hero gets one artifact and does everything that can wake up its power.
    void SelfTest::_testItem( const int32_t index )
    {
        const ItemInfo & info = getItems()[static_cast<size_t>( index )];
        const std::string name = info.name;
        bool isUseful = false;

        if ( info.id != index + 1 || *info.name == 0 || *info.description == 0 || info.artifactId <= 0 ) {
            _fail( name + ": there is no name, no text, no picture or a wrong number.", "the list of artifacts." );
        }

        for ( int32_t heroIndex = 0; heroIndex < static_cast<int32_t>( HeroType::COUNT ); ++heroIndex ) {
            const uint32_t seed = _seed + static_cast<uint32_t>( index * 10 + heroIndex );
            Rand::PCG32 generator( seed );
            World world( static_cast<HeroType>( heroIndex ), seed );
            const std::string place = name + ", " + getHeroName( world.heroType );
            const bool isRealTime = heroIndex % 2 != 0;

            const HeroStats before = world.stats;
            const auto getState = [&world]() {
                return std::array<int32_t, 11>{ world.hero.maxHp,
                                                world.hero.monsterId,
                                                world.gold,
                                                world.keys,
                                                world.shield,
                                                world.bonusDamage,
                                                world.abilityCooldown,
                                                world.consumables[0] + world.consumables[1] + world.consumables[2],
                                                static_cast<int32_t>( world.items.size() ),
                                                static_cast<int32_t>( world.enemies.size() ),
                                                static_cast<int32_t>( std::count_if( world.floor.cells.begin(), world.floor.cells.end(),
                                                                                     []( const Cell & cell ) { return cell.isExplored; } ) ) };
            };
            const auto stateBefore = getState();
            const auto look = [&world, &isUseful, itemId = info.id]() {
                for ( const Event & event : world.takeEvents() ) {
                    isUseful = isUseful || ( event.type == EventType::ITEM_POWER && event.itemId == itemId );
                }
            };
            world.addItem( info.id );
            world.finishChanges();
            look();
            const HeroStats & after = world.stats;
            isUseful = isUseful || getState()[7] != stateBefore[7] || getState()[2] != stateBefore[2] || getState()[4] != stateBefore[4]
                       || getState()[10] != stateBefore[10] || before.damage != after.damage || before.maxHp != after.maxHp
                       || before.criticalChance != after.criticalChance || before.armor != after.armor || before.reach != after.reach
                       || before.shootingRange != after.shootingRange || before.dodgeChance != after.dodgeChance || before.lightRadius != after.lightRadius
                       || before.torchTurns != after.torchTurns || before.goldBonus != after.goldBonus || before.freeStepPeriod != after.freeStepPeriod
                       || before.abilityCooldown != after.abilityCooldown || before.shopDiscount != after.shopDiscount || before.luck != after.luck
                       || before.isFlying != after.isFlying || before.isFireproof != after.isFireproof || before.monsterId != after.monsterId;

            for ( int32_t round = 0; round < 6 && world.state == RunState::PLAYING; ++round ) {
                world.cheats.isImmortal = round != 4;
                world.goToFloor( 1 + round );
                look();
                _checkWorld( world, place );
                makeTestRoom( world, 11, 9 );
                world.floor.rooms.front().isCleared = false;
                world.hero.hp = world.hero.maxHp;
                world.gold = 15;
                world.abilityCooldown = 0;

                for ( int32_t i = 0; i < 4; ++i ) {
                    const std::vector<EnemyInfo> & enemies = getEnemies();
                    Actor enemy
                        = makeEnemy( static_cast<int32_t>( Rand::uniformIntDistribution( 0, static_cast<uint32_t>( enemies.size() ) - 1, generator ) ), world.depth );
                    enemy.isAwake = i < 3;
                    enemy.pos = world.hero.pos + directions4[static_cast<size_t>( i )] * ( 1 + round % 2 + i % 2 );
                    world.addEnemy( enemy );
                }
                // Something too expensive for the shop.
                Pickup pickup;
                pickup.type = PickupType::CONSUMABLE;
                pickup.goldPrice = 16;
                pickup.pos = world.hero.pos + Pos{ 1, 1 };
                world.addPickup( pickup );
                world.finishChanges();

                for ( int32_t turn = 0; turn < 60 && world.state == RunState::PLAYING; ++turn ) {
                    if ( round == 4 && turn == 20 ) {
                        // Nearly dead.
                        world.hero.hp = 1;
                    }
                    if ( turn == 50 ) {
                        // Then the room is empty.
                        for ( Actor & enemy : world.enemies ) {
                            Damage damage;
                            damage.amount = 200;
                            damage.sourceId = heroId;
                            world.hurt( enemy, damage );
                        }
                        world.finishChanges();
                    }

                    makeTurn( world, getRandomAction( world, generator ), isRealTime );
                    look();
                    // Some artifacts only burn the floor behind the hero.
                    const Pos back = world.hero.pos - world.hero.facing;
                    isUseful = isUseful || ( info.family == Family::FIRE && world.floor.isInside( back ) && world.floor.at( back ).fire > 0 );
                    _checkWorld( world, place );
                }
            }
        }

        if ( !isUseful ) {
            _fail( name + " has never worked.", info.description );
        }
    }

    void SelfTest::_testAbility( const int32_t index )
    {
        const HeroType type = static_cast<HeroType>( index );
        const std::string name = std::string( getHeroName( type ) ) + ", " + getHero( type ).abilityName;
        World world( type, _seed + static_cast<uint32_t>( index ) );
        world.cheats.isImmortal = true;

        int32_t count = 0;
        for ( int32_t depth = 1; depth <= floorCount; ++depth ) {
            for ( const Pos & direction : directions4 ) {
                for ( int32_t distance = 0; distance <= 4; ++distance ) {
                    world.goToFloor( depth );
                    makeTestRoom( world, 11, 11 );
                    if ( distance > 0 ) {
                        // Nobody is there at first.
                        Actor enemy = makeEnemy( 1, depth );
                        enemy.isAwake = true;
                        enemy.pos = world.hero.pos + direction * distance;
                        world.addEnemy( enemy );
                        world.finishChanges();
                    }
                    world.takeEvents();
                    world.abilityCooldown = 0;

                    const bool isDone = world.act( { ActionType::ABILITY, direction, 0, distance % 2 != 0 } );
                    const std::vector<Event> events = world.takeEvents();
                    const bool isShown = std::any_of( events.begin(), events.end(), []( const Event & event ) { return event.type == EventType::ABILITY; } );
                    count += isDone ? 1 : 0;
                    if ( isDone != isShown ) {
                        _fail( name + ": the ability is not shown.", "direction " + toText( direction ) );
                    }
                    if ( isDone && world.abilityCooldown <= 0 ) {
                        _fail( name + ": there is no pause after the ability.", "direction " + toText( direction ) );
                    }
                    if ( !isDone && distance > 0 ) {
                        _fail( name + ": it does not work on an enemy.", "distance " + std::to_string( distance ) + ", direction " + toText( direction ) );
                    }
                    for ( int32_t turn = 0; turn < 8; ++turn ) {
                        makeTurn( world, { ActionType::WAIT, {}, 0 }, distance % 2 != 0 );
                        _checkWorld( world, name );
                    }
                }
            }
        }

        if ( count == 0 ) {
            _fail( name + " never works.", "everywhere." );
        }
    }

    // The run is played, closed in the middle and continued several times.
    void SelfTest::_testSave( const int32_t index )
    {
        const std::string path = getUserFilePath( "fheroes2_dungeon_selftest.save" );
        const bool isRealTime = index % 2 != 0;

        RunSetup setup;
        setup.heroType = static_cast<HeroType>( index / 2 );
        setup.lockedItems = { 3, 5, 8 };
        std::string place = std::string( getHeroName( setup.heroType ) ) + ( isRealTime ? ", real time" : ", turns" );

        // Weak players die soon, so there are several tries.
        int32_t turns = 0;
        for ( uint32_t attempt = 0; attempt < 12 && turns < 500; ++attempt ) {
            setup.seed = _seed + static_cast<uint32_t>( index ) * 100 + attempt;
            Rand::PCG32 generator( setup.seed );
            std::unique_ptr<SavedRun> run = std::make_unique<SavedRun>( setup, path );
            if ( !System::IsFile( path ) ) {
                _fail( "The file of the run cannot be written.", path );
                return;
            }

            for ( int32_t turn = 0; turn < 400 && run->getWorld().state == RunState::PLAYING; ++turn, ++turns ) {
                Action action = getUsefulAction( run->getWorld(), generator );
                action.isFree = isRealTime;
                run->act( action );
                for ( int32_t group = 0; isRealTime && group < clockGroupCount; ++group ) {
                    run->act( { ActionType::CLOCK, {}, group } );
                }
                _checkWorld( run->getWorld(), place );

                if ( turn % 60 != 59 || run->getWorld().state != RunState::PLAYING ) {
                    continue;
                }

                const uint32_t checksum = getChecksum( run->getWorld() );
                run.reset();

                const bool isDamaged = turn % 120 == 59;
                if ( isDamaged ) {
                    // The game crashed while it was writing the next action.
                    std::ofstream file( path, std::ios::binary | std::ios::app );
                    file << "abc";
                }

                SavedRun::LoadResult result = SavedRun::LoadResult::NOTHING;
                run = SavedRun::load( result, path );
                if ( run == nullptr ) {
                    _fail( isDamaged ? "The run is lost after a crash." : "The saved run cannot be continued.", place + ", seed " + std::to_string( setup.seed ) );
                    break;
                }
                if ( getChecksum( run->getWorld() ) != checksum ) {
                    _fail( "The continued run is different.", place + ", seed " + std::to_string( setup.seed ) );
                }
                run->getWorld().takeEvents();
            }

            if ( run == nullptr ) {
                break;
            }
            if ( run->getWorld().state != RunState::PLAYING ) {
                if ( System::IsFile( path ) ) {
                    _fail( "The file of a finished run is still here.", place );
                }
                continue;
            }

            // A test run leaves the file as it is.
            const uint32_t checksum = getChecksum( run->getWorld() );
            run->makeTest();
            run->getWorld().gold += 1000;
            run->act( { ActionType::WAIT, {}, 0 } );
            run.reset();
            SavedRun::LoadResult result = SavedRun::LoadResult::NOTHING;
            run = SavedRun::load( result, path );
            if ( run == nullptr || getChecksum( run->getWorld() ) != checksum ) {
                _fail( "A test run has changed the saved one.", place );
            }
            run.reset();

            // A wrong file must not break the game.
            {
                std::ofstream file( path, std::ios::binary | std::ios::in | std::ios::out );
                file.seekp( 60 );
                file << "wrong";
            }
            run = SavedRun::load( result, path );
            if ( run != nullptr || result != SavedRun::LoadResult::UNUSABLE ) {
                _fail( "A damaged file was accepted.", place );
            }
        }

        if ( System::IsFile( path ) ) {
            System::Unlink( path );
        }
    }

    // Long games through the whole dungeon with many artifacts.
    void SelfTest::_testRun( const int32_t index )
    {
        const uint32_t seed = _seed + static_cast<uint32_t>( index ) * 7;
        const bool isRealTime = index % 4 != 0;
        Rand::PCG32 generator( seed );
        World world( static_cast<HeroType>( index % static_cast<int32_t>( HeroType::COUNT ) ), seed );
        world.cheats.isImmortal = true;
        const std::string place = std::string( "seed " ) + std::to_string( seed ) + ", " + getHeroName( world.heroType ) + ( isRealTime ? ", real time" : ", turns" );

        int32_t floorTurns = 0;
        int32_t lastDepth = world.depth;
        for ( int32_t turn = 0; turn < 900 && world.state == RunState::PLAYING; ++turn ) {
            if ( turn % 60 == 0 && world.items.size() < 25 ) {
                const int32_t itemId = getRandomItem( world );
                if ( itemId > 0 ) {
                    world.addItem( itemId );
                    world.finishChanges();
                }
            }
            if ( turn % 25 == 0 ) {
                world.consumables = { 2, 2, 2 };
                world.gold += 10;
            }

            makeTurn( world, getUsefulAction( world, generator ), isRealTime );
            _checkWorld( world, place );

            floorTurns = world.depth == lastDepth ? floorTurns + 1 : 0;
            lastDepth = world.depth;
            if ( floorTurns > 150 && world.depth < floorCount && world.state == RunState::PLAYING ) {
                world.goToFloor( world.depth + 1 );
            }
        }
    }

    int runSelfTest()
    {
        const auto start = std::chrono::steady_clock::now();

        std::cout << "Self-test of the dungeon" << std::endl;

        SelfTest test( 1000 );
        size_t shown = 0;
        bool isRunning = true;
        while ( isRunning ) {
            isRunning = test.step();
            for ( ; shown < test.getReport().size(); ++shown ) {
                std::cout << test.getReport()[shown] << std::endl;
            }
        }

        std::cout << std::chrono::duration_cast<std::chrono::seconds>( std::chrono::steady_clock::now() - start ).count() << " seconds" << std::endl;
        return test.getFailureCount() == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
    }
}
