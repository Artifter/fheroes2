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

#include "dungeon_generator.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <utility>

#include "color.h"
#include "ground.h"
#include "map_object_info.h"
#include "maps_fileinfo.h"
#include "math_base.h"
#include "monster.h"
#include "mp2.h"
#include "race.h"
#include "rand.h"

namespace
{
    // A floor consists of 3 x 3 cells. Every cell contains not more than one room.
    constexpr int32_t cellsPerSide{ 3 };
    constexpr int32_t cellSize{ 12 };
    constexpr int32_t mapSize{ cellsPerSide * cellSize };

    constexpr int32_t minRoomWidth{ 6 };
    constexpr int32_t maxRoomWidth{ 9 };
    constexpr int32_t minRoomHeight{ 5 };
    constexpr int32_t maxRoomHeight{ 8 };

    constexpr int32_t roomCount{ 8 };

    using Maps::ObjectGroup;

    struct Room
    {
        fheroes2::Rect area;
        std::vector<size_t> neighbors;
        bool isPresent{ false };
    };

    struct Corridor
    {
        size_t from{ 0 };
        size_t to{ 0 };
        std::vector<fheroes2::Point> tiles;
    };

    class FloorBuilder
    {
    public:
        FloorBuilder( const Dungeon::FloorConfig & config, const uint32_t seed )
            : _config( config )
            , _gen( seed )
        {
            _isWall.fill( true );
            _isSolid.fill( false );
            _isUsed.fill( false );
        }

        // Returns false if this floor is not good enough.
        bool build( Dungeon::Floor & result )
        {
            if ( !createRooms() ) {
                return false;
            }

            if ( !furnishRooms() || !isFloorValid() ) {
                return false;
            }

            decorate();
            fillMap();

            result = std::move( _floor );
            return true;
        }

    private:
        const Dungeon::FloorConfig & _config;
        Rand::PCG32 _gen;

        Dungeon::Floor _floor;

        std::array<Room, cellsPerSide * cellsPerSide> _rooms;
        std::vector<Corridor> _corridors;

        std::array<bool, mapSize * mapSize> _isWall;
        // Permanent obstacles.
        std::array<bool, mapSize * mapSize> _isSolid;
        // Any objects, including the ones which can be removed by a hero.
        std::array<bool, mapSize * mapSize> _isUsed;

        // Tiles that must be reachable from the start: before and after opening the vault.
        std::vector<int32_t> _targets;
        std::vector<int32_t> _vaultTargets;

        int32_t _barrierTile{ -1 };
        uint32_t _lastObjectId{ 0 };

        int32_t random( const int32_t min, const int32_t max )
        {
            return static_cast<int32_t>( Rand::GetWithGen( static_cast<uint32_t>( min ), static_cast<uint32_t>( max ), _gen ) );
        }

        static int32_t toIndex( const fheroes2::Point & point )
        {
            return point.y * mapSize + point.x;
        }

        static fheroes2::Point toPoint( const int32_t index )
        {
            return { index % mapSize, index / mapSize };
        }

        // The outer border of the map is always a wall.
        static bool isInside( const fheroes2::Point & point )
        {
            return point.x > 0 && point.y > 0 && point.x < mapSize - 1 && point.y < mapSize - 1;
        }

        bool isFreeFloor( const fheroes2::Point & point ) const
        {
            return isInside( point ) && !_isWall[toIndex( point )] && !_isUsed[toIndex( point )];
        }

        bool createRooms()
        {
            std::vector<size_t> cells;
            for ( size_t i = 0; i < _rooms.size(); ++i ) {
                cells.push_back( i );
            }

            // The middle cell must always be present, otherwise the floor turns into a single long ring.
            std::vector<size_t> removable{ 0, 1, 2, 3, 5, 6, 7, 8 };
            Rand::ShuffleWithGen( removable, _gen );
            for ( int32_t i = 0; i < cellsPerSide * cellsPerSide - roomCount; ++i ) {
                cells.erase( std::find( cells.begin(), cells.end(), removable[i] ) );
            }

            for ( const size_t cell : cells ) {
                Room & room = _rooms[cell];
                room.isPresent = true;
                room.area.width = random( minRoomWidth, maxRoomWidth );
                room.area.height = random( minRoomHeight, maxRoomHeight );

                // Leave at least 1 wall on the left and at the bottom of the cell and 2 on the other sides, so there is always a place for a corridor.
                const int32_t cellX = static_cast<int32_t>( cell ) % cellsPerSide * cellSize;
                const int32_t cellY = static_cast<int32_t>( cell ) / cellsPerSide * cellSize;
                room.area.x = cellX + random( 1, cellSize - room.area.width - 2 );
                room.area.y = cellY + random( 2, cellSize - room.area.height - 1 );

                for ( int32_t y = room.area.y; y < room.area.y + room.area.height; ++y ) {
                    for ( int32_t x = room.area.x; x < room.area.x + room.area.width; ++x ) {
                        _isWall[toIndex( { x, y } )] = false;
                    }
                }
            }

            // Connect all rooms by a random tree and then add one more corridor to have a loop.
            std::vector<std::pair<size_t, size_t>> unusedLinks;
            for ( const size_t cell : cells ) {
                if ( cell % cellsPerSide + 1 < cellsPerSide && _rooms[cell + 1].isPresent ) {
                    unusedLinks.emplace_back( cell, cell + 1 );
                }
                if ( cell + cellsPerSide < _rooms.size() && _rooms[cell + cellsPerSide].isPresent ) {
                    unusedLinks.emplace_back( cell, cell + cellsPerSide );
                }
            }
            Rand::ShuffleWithGen( unusedLinks, _gen );

            std::vector<size_t> groups( _rooms.size() );
            for ( size_t i = 0; i < groups.size(); ++i ) {
                groups[i] = i;
            }

            size_t linkCount = 0;
            for ( auto iter = unusedLinks.begin(); iter != unusedLinks.end(); ) {
                const size_t groupFrom = groups[iter->first];
                const size_t groupTo = groups[iter->second];
                if ( groupFrom == groupTo ) {
                    ++iter;
                    continue;
                }

                std::replace( groups.begin(), groups.end(), groupFrom, groupTo );
                link( iter->first, iter->second );
                ++linkCount;
                iter = unusedLinks.erase( iter );
            }

            if ( linkCount + 1 != cells.size() ) {
                return false;
            }

            // Do not touch dead ends: they are needed for the start, the stairs and the vault.
            for ( const auto & [from, to] : unusedLinks ) {
                if ( _rooms[from].neighbors.size() > 1 && _rooms[to].neighbors.size() > 1 ) {
                    link( from, to );
                    break;
                }
            }

            return true;
        }

        void link( const size_t from, const size_t to )
        {
            _rooms[from].neighbors.push_back( to );
            _rooms[to].neighbors.push_back( from );

            const fheroes2::Rect & first = _rooms[from].area;
            const fheroes2::Rect & second = _rooms[to].area;

            Corridor corridor;
            corridor.from = from;
            corridor.to = to;

            const bool isHorizontal = ( to == from + 1 );

            // 'Along' is the direction of the corridor, 'across' is the other one.
            const int32_t startAlong = isHorizontal ? first.x + first.width : first.y + first.height;
            const int32_t endAlong = ( isHorizontal ? second.x : second.y ) - 1;

            const int32_t firstMin = isHorizontal ? first.y : first.x;
            const int32_t firstMax = firstMin + ( isHorizontal ? first.height : first.width ) - 1;
            const int32_t secondMin = isHorizontal ? second.y : second.x;
            const int32_t secondMax = secondMin + ( isHorizontal ? second.height : second.width ) - 1;

            int32_t startAcross = 0;
            int32_t endAcross = 0;

            if ( const int32_t commonMin = std::max( firstMin, secondMin ), commonMax = std::min( firstMax, secondMax ); commonMin <= commonMax ) {
                startAcross = random( commonMin, commonMax );
                endAcross = startAcross;
            }
            else {
                startAcross = random( firstMin, firstMax );
                endAcross = random( secondMin, secondMax );
            }

            const int32_t turnAlong = random( startAlong, endAlong );

            const auto addTile = [&corridor, isHorizontal]( const int32_t along, const int32_t across ) {
                corridor.tiles.emplace_back( isHorizontal ? along : across, isHorizontal ? across : along );
            };

            for ( int32_t along = startAlong; along < turnAlong; ++along ) {
                addTile( along, startAcross );
            }

            const int32_t acrossStep = startAcross <= endAcross ? 1 : -1;
            for ( int32_t across = startAcross; across != endAcross; across += acrossStep ) {
                addTile( turnAlong, across );
            }

            for ( int32_t along = turnAlong; along <= endAlong; ++along ) {
                addTile( along, endAcross );
            }

            for ( const fheroes2::Point & tile : corridor.tiles ) {
                _isWall[toIndex( tile )] = false;
            }

            _corridors.push_back( std::move( corridor ) );
        }

        // Returns the number of corridors between the given room and all other rooms.
        std::array<int32_t, cellsPerSide * cellsPerSide> getRoomDistances( const size_t start ) const
        {
            std::array<int32_t, cellsPerSide * cellsPerSide> distances;
            distances.fill( -1 );
            distances[start] = 0;

            std::vector<size_t> queue{ start };
            for ( size_t i = 0; i < queue.size(); ++i ) {
                for ( const size_t neighbor : _rooms[queue[i]].neighbors ) {
                    if ( distances[neighbor] < 0 ) {
                        distances[neighbor] = distances[queue[i]] + 1;
                        queue.push_back( neighbor );
                    }
                }
            }

            return distances;
        }

        static int32_t findObject( const ObjectGroup group, const MP2::MapObjectType type, const std::initializer_list<MP2::ObjectIcnType> preferredSprites )
        {
            const auto & objects = Maps::getObjectsByGroup( group );

            for ( const MP2::ObjectIcnType icnType : preferredSprites ) {
                for ( size_t i = 0; i < objects.size(); ++i ) {
                    if ( objects[i].objectType == type && objects[i].groundLevelParts.front().icnType == icnType ) {
                        return static_cast<int32_t>( i );
                    }
                }
            }

            for ( size_t i = 0; i < objects.size(); ++i ) {
                if ( objects[i].objectType == type ) {
                    return static_cast<int32_t>( i );
                }
            }

            assert( 0 );
            return -1;
        }

        static int32_t findObjectByMetadata( const ObjectGroup group, const MP2::MapObjectType type, const uint32_t value )
        {
            const auto & objects = Maps::getObjectsByGroup( group );

            for ( size_t i = 0; i < objects.size(); ++i ) {
                if ( objects[i].objectType == type && objects[i].metadata[0] == value ) {
                    return static_cast<int32_t>( i );
                }
            }

            assert( 0 );
            return -1;
        }

        uint32_t addObject( const ObjectGroup group, const int32_t objectIndex, const fheroes2::Point & point )
        {
            assert( objectIndex >= 0 );

            ++_lastObjectId;

            Maps::Map_Format::TileObjectInfo info;
            info.id = _lastObjectId;
            info.group = group;
            info.index = static_cast<uint32_t>( objectIndex );

            _floor.map.tiles[toIndex( point )].objects.push_back( info );
            _isUsed[toIndex( point )] = true;

            return _lastObjectId;
        }

        // Places an object with an entrance: a hero has to be able to come to the tile below it.
        bool placeBuilding( const ObjectGroup group, const int32_t objectIndex, const Room & room, std::vector<int32_t> & targets, fheroes2::Point & place )
        {
            const Maps::ObjectInfo & info = Maps::getObjectInfo( group, objectIndex );

            std::vector<fheroes2::Point> solidTiles = Maps::getGroundLevelOccupiedTileOffset( info );
            // The hero can walk behind tall objects but it is hard to notice him there.
            for ( const auto & part : info.topLevelParts ) {
                solidTiles.push_back( part.tileOffset );
            }

            std::vector<fheroes2::Point> places;
            for ( int32_t y = room.area.y; y < room.area.y + room.area.height; ++y ) {
                for ( int32_t x = room.area.x; x < room.area.x + room.area.width; ++x ) {
                    const fheroes2::Point point{ x, y };

                    if ( !isFreeFloor( { x - 1, y + 1 } ) || !isFreeFloor( { x, y + 1 } ) || !isFreeFloor( { x + 1, y + 1 } ) || !isFreeFloor( { x, y + 2 } ) ) {
                        continue;
                    }

                    const bool isPlaceFree
                        = std::all_of( solidTiles.begin(), solidTiles.end(), [this, &point]( const fheroes2::Point & offset ) { return isFreeFloor( point + offset ); } );
                    if ( isPlaceFree && !isNextToCorridor( point, solidTiles ) ) {
                        places.push_back( point );
                    }
                }
            }

            if ( places.empty() ) {
                return false;
            }

            place = Rand::GetWithGen( places, _gen );
            addObject( group, objectIndex, place );

            for ( const fheroes2::Point & offset : solidTiles ) {
                _isUsed[toIndex( place + offset )] = true;
                _isSolid[toIndex( place + offset )] = true;
            }

            // Keep the entrance free.
            _isUsed[toIndex( place + fheroes2::Point{ 0, 1 } )] = true;
            targets.push_back( toIndex( place + fheroes2::Point{ 0, 1 } ) );

            return true;
        }

        bool isNextToCorridor( const fheroes2::Point & place, const std::vector<fheroes2::Point> & offsets ) const
        {
            for ( const Corridor & corridor : _corridors ) {
                for ( const fheroes2::Point & end : { corridor.tiles.front(), corridor.tiles.back() } ) {
                    for ( const fheroes2::Point & offset : offsets ) {
                        const fheroes2::Point tile = place + offset;
                        if ( std::abs( tile.x - end.x ) <= 1 && std::abs( tile.y - end.y ) <= 1 ) {
                            return true;
                        }
                    }
                }
            }

            return false;
        }

        // Finds a tile for an object that will disappear after visiting it.
        bool findPlace( const Room & room, fheroes2::Point & place )
        {
            std::vector<fheroes2::Point> places;
            for ( int32_t y = room.area.y; y < room.area.y + room.area.height; ++y ) {
                for ( int32_t x = room.area.x; x < room.area.x + room.area.width; ++x ) {
                    const fheroes2::Point point{ x, y };
                    if ( isFreeFloor( point ) && !isNextToCorridor( point, { { 0, 0 } } ) ) {
                        places.push_back( point );
                    }
                }
            }

            if ( places.empty() ) {
                return false;
            }

            place = Rand::GetWithGen( places, _gen );
            return true;
        }

        bool findPlaceNear( const fheroes2::Point & center, fheroes2::Point & place )
        {
            std::vector<fheroes2::Point> places;
            for ( int32_t y = -1; y <= 1; ++y ) {
                for ( int32_t x = -1; x <= 1; ++x ) {
                    if ( const fheroes2::Point point{ center.x + x, center.y + y }; isFreeFloor( point ) ) {
                        places.push_back( point );
                    }
                }
            }

            if ( places.empty() ) {
                return false;
            }

            place = Rand::GetWithGen( places, _gen );
            return true;
        }

        void placeMonster( const int monsterId, const double strength, const fheroes2::Point & point )
        {
            const uint32_t objectId
                = addObject( ObjectGroup::MONSTERS, findObjectByMetadata( ObjectGroup::MONSTERS, MP2::OBJ_MONSTER, static_cast<uint32_t>( monsterId ) ), point );

            const double monsterStrength = Monster( monsterId ).GetMonsterStrength();
            assert( monsterStrength > 0 );

            // Make groups slightly different.
            const double count = strength / monsterStrength * random( 85, 115 ) / 100;

            Maps::Map_Format::MonsterMetadata metadata;
            metadata.count = std::max( 1, static_cast<int32_t>( std::lround( count ) ) );
            _floor.map.monsterMetadata.try_emplace( objectId, std::move( metadata ) );
        }

        int getRandomGuard()
        {
            // The deeper floors have more dangerous inhabitants.
            static const std::vector<int> weakGuards{ Monster::SKELETON, Monster::ZOMBIE, Monster::MUTANT_ZOMBIE };
            static const std::vector<int> strongGuards{ Monster::SKELETON, Monster::MUMMY, Monster::ROYAL_MUMMY, Monster::VAMPIRE };

            return Rand::GetWithGen( _config.floor > 1 ? strongGuards : weakGuards, _gen );
        }

        void placeArtifact( const int32_t artifactId, const fheroes2::Point & point, std::vector<int32_t> & targets )
        {
            const uint32_t objectId = addObject( ObjectGroup::ADVENTURE_ARTIFACTS,
                                                 findObjectByMetadata( ObjectGroup::ADVENTURE_ARTIFACTS, MP2::OBJ_ARTIFACT, static_cast<uint32_t>( artifactId ) ), point );
            _floor.map.artifactMetadata.try_emplace( objectId );
            targets.push_back( toIndex( point ) );
        }

        void placeChest( const fheroes2::Point & point, std::vector<int32_t> & targets )
        {
            addObject( ObjectGroup::ADVENTURE_TREASURES,
                       findObject( ObjectGroup::ADVENTURE_TREASURES, MP2::OBJ_TREASURE_CHEST, { MP2::OBJ_ICN_TYPE_OBJNRSRC } ), point );
            targets.push_back( toIndex( point ) );
            _floor.chestTiles.push_back( toIndex( point ) );
        }

        bool furnishRooms()
        {
            _floor.map.width = mapSize;
            _floor.map.tiles.resize( static_cast<size_t>( mapSize ) * mapSize );

            std::vector<size_t> deadEnds;
            std::vector<size_t> otherRooms;
            for ( size_t i = 0; i < _rooms.size(); ++i ) {
                if ( _rooms[i].isPresent ) {
                    ( _rooms[i].neighbors.size() == 1 ? deadEnds : otherRooms ).push_back( i );
                }
            }

            if ( deadEnds.size() < 3 ) {
                return false;
            }

            Rand::ShuffleWithGen( deadEnds, _gen );

            // The stairs are in the most distant dead end from the start.
            const size_t start = deadEnds.front();
            const auto distances = getRoomDistances( start );
            std::stable_sort( deadEnds.begin() + 1, deadEnds.end(), [&distances]( const size_t left, const size_t right ) { return distances[left] > distances[right]; } );

            const size_t stairs = deadEnds[1];
            const size_t vault = deadEnds[2];
            if ( distances[stairs] < 3 ) {
                return false;
            }

            // The rest of dead ends are ordinary rooms.
            otherRooms.insert( otherRooms.end(), deadEnds.begin() + 3, deadEnds.end() );
            Rand::ShuffleWithGen( otherRooms, _gen );
            assert( otherRooms.size() == roomCount - 3 );

            // The key must not be next to the vault, otherwise there is no point in having it.
            const auto keyIter = std::find_if( otherRooms.begin(), otherRooms.end(), [this, vault, start]( const size_t room ) {
                const auto & neighbors = _rooms[room].neighbors;
                return std::find( neighbors.begin(), neighbors.end(), vault ) == neighbors.end()
                       && std::find( neighbors.begin(), neighbors.end(), start ) == neighbors.end();
            } );
            if ( keyIter == otherRooms.end() ) {
                return false;
            }
            const size_t key = *keyIter;
            otherRooms.erase( keyIter );

            return furnishStart( _rooms[start] ) && furnishStairs( _rooms[stairs] ) && furnishVault( vault ) && furnishKeyRoom( _rooms[key] )
                   && furnishTreasury( _rooms[otherRooms[0]] ) && furnishBarracks( _rooms[otherRooms[1]] ) && furnishTemple( _rooms[otherRooms[2]] )
                   && furnishStall( _rooms[otherRooms[3]] );
        }

        bool furnishStart( const Room & room )
        {
            fheroes2::Point place;
            if ( !findPlace( room, place ) ) {
                return false;
            }

            _floor.startTile = toIndex( place );

            const auto & heroes = Maps::getObjectsByGroup( ObjectGroup::KINGDOM_HEROES );
            const auto iter = std::find_if( heroes.begin(), heroes.end(), [this]( const Maps::ObjectInfo & info ) {
                return info.metadata[0] == static_cast<uint32_t>( Color::GetIndex( PlayerColor::BLUE ) )
                       && Race::IndexToRace( static_cast<int>( info.metadata[1] ) ) == _config.race;
            } );
            assert( iter != heroes.end() );

            const uint32_t objectId = addObject( ObjectGroup::KINGDOM_HEROES, static_cast<int32_t>( iter - heroes.begin() ), place );
            _floor.map.heroMetadata.try_emplace( objectId ).first->second.race = static_cast<uint8_t>( _config.race );

            if ( _config.firstArtifact != 0 ) {
                if ( !findPlace( room, place ) ) {
                    return false;
                }

                placeArtifact( _config.firstArtifact, place, _targets );
            }

            return true;
        }

        bool furnishStairs( const Room & room )
        {
            fheroes2::Point place;
            if ( !placeBuilding( ObjectGroup::ADVENTURE_MINES, findObject( ObjectGroup::ADVENTURE_MINES, MP2::OBJ_ABANDONED_MINE, { MP2::OBJ_ICN_TYPE_MTNCRCK } ), room,
                                 _targets, place ) ) {
                return false;
            }

            _floor.stairsTile = toIndex( place );

            place.y += 1;
            _floor.stairsGuardTile = toIndex( place );

            if ( _config.isLastFloor ) {
                placeMonster( Monster::GHOST, _config.guardStrength, place );
            }
            else {
                placeMonster( getRandomGuard(), _config.guardStrength * 1.2, place );
            }

            return true;
        }

        bool furnishVault( const size_t vault )
        {
            const Room & room = _rooms[vault];

            const auto corridorIter
                = std::find_if( _corridors.begin(), _corridors.end(), [vault]( const Corridor & corridor ) { return corridor.from == vault || corridor.to == vault; } );
            assert( corridorIter != _corridors.end() );

            // The barrier stands right at the entrance to the vault.
            const fheroes2::Point barrier = ( corridorIter->from == vault ) ? corridorIter->tiles.front() : corridorIter->tiles.back();
            _barrierTile = toIndex( barrier );
            if ( _isUsed[_barrierTile] ) {
                return false;
            }

            const int32_t barrierIndex = findObject( ObjectGroup::ADVENTURE_MISCELLANEOUS, MP2::OBJ_BARRIER, {} );
            addObject( ObjectGroup::ADVENTURE_MISCELLANEOUS, barrierIndex, barrier );

            for ( const int32_t artifactId : _config.vaultArtifacts ) {
                fheroes2::Point place;
                if ( !findPlace( room, place ) ) {
                    return false;
                }

                placeArtifact( artifactId, place, _vaultTargets );
            }

            fheroes2::Point place;
            if ( !findPlace( room, place ) ) {
                return false;
            }

            placeChest( place, _vaultTargets );
            return true;
        }

        bool furnishKeyRoom( const Room & room )
        {
            fheroes2::Point place;
            if ( !placeBuilding( ObjectGroup::ADVENTURE_MISCELLANEOUS, findObject( ObjectGroup::ADVENTURE_MISCELLANEOUS, MP2::OBJ_TRAVELLER_TENT, {} ), room, _targets,
                                 place ) ) {
                return false;
            }

            place.y += 1;
            placeMonster( getRandomGuard(), _config.guardStrength, place );

            // Ghosts hunt for everyone who comes too close.
            if ( !findPlace( room, place ) ) {
                return false;
            }
            placeHunter( place );

            return true;
        }

        void placeHunter( const fheroes2::Point & point )
        {
            placeMonster( Monster::GHOST, _config.hunterStrength, point );
            _floor.hunterTiles.push_back( toIndex( point ) );
        }

        bool furnishTreasury( const Room & room )
        {
            fheroes2::Point chest;
            fheroes2::Point place;
            if ( !findPlace( room, chest ) ) {
                return false;
            }
            placeChest( chest, _targets );

            if ( !findPlaceNear( chest, place ) ) {
                return false;
            }
            placeMonster( getRandomGuard(), _config.guardStrength, place );

            if ( !findPlaceNear( place, place ) ) {
                return false;
            }
            placeArtifact( _config.guardedArtifact, place, _targets );

            return true;
        }

        bool furnishBarracks( const Room & room )
        {
            fheroes2::Point place;
            if ( !placeBuilding( ObjectGroup::ADVENTURE_DWELLINGS, findObject( ObjectGroup::ADVENTURE_DWELLINGS, MP2::OBJ_ARCHER_HOUSE, {} ), room, _targets, place )
                 || !findPlace( room, place ) ) {
                return false;
            }

            placeChest( place, _targets );
            return true;
        }

        bool furnishTemple( const Room & room )
        {
            fheroes2::Point place;
            if ( !placeBuilding( ObjectGroup::ADVENTURE_POWER_UPS,
                                 findObject( ObjectGroup::ADVENTURE_POWER_UPS, MP2::OBJ_TEMPLE, { MP2::OBJ_ICN_TYPE_OBJNCRCK, MP2::OBJ_ICN_TYPE_OBJNMUL2 } ), room, _targets,
                                 place ) ) {
                return false;
            }

            if ( _config.isLastFloor ) {
                if ( !findPlace( room, place ) ) {
                    return false;
                }
                placeHunter( place );
            }

            return true;
        }

        bool furnishStall( const Room & room )
        {
            fheroes2::Point place;
            if ( !findPlace( room, place ) ) {
                return false;
            }

            placeArtifact( _config.soldArtifact, place, _targets );
            _floor.soldArtifactTile = toIndex( place );

            return true;
        }

        std::vector<bool> getReachableTiles( const bool isBarrierOpen ) const
        {
            std::vector<bool> isReached( _isWall.size(), false );
            isReached[_floor.startTile] = true;

            std::vector<int32_t> queue{ _floor.startTile };
            for ( size_t i = 0; i < queue.size(); ++i ) {
                const fheroes2::Point current = toPoint( queue[i] );

                for ( int32_t y = -1; y <= 1; ++y ) {
                    for ( int32_t x = -1; x <= 1; ++x ) {
                        const fheroes2::Point next{ current.x + x, current.y + y };
                        const int32_t index = toIndex( next );
                        if ( !isInside( next ) || isReached[index] || _isWall[index] || _isSolid[index] || ( index == _barrierTile && !isBarrierOpen ) ) {
                            continue;
                        }

                        isReached[index] = true;
                        queue.push_back( index );
                    }
                }
            }

            return isReached;
        }

        bool isFloorValid() const
        {
            const std::vector<bool> closedVault = getReachableTiles( false );
            const std::vector<bool> openVault = getReachableTiles( true );

            const auto isReachedWhenClosed = [&closedVault]( const int32_t index ) { return closedVault[index]; };
            const auto isReachedWhenOpen = [&openVault]( const int32_t index ) { return openVault[index]; };

            return std::all_of( _targets.begin(), _targets.end(), isReachedWhenClosed ) && std::none_of( _vaultTargets.begin(), _vaultTargets.end(), isReachedWhenClosed )
                   && std::all_of( _vaultTargets.begin(), _vaultTargets.end(), isReachedWhenOpen );
        }

        void decorate()
        {
            // Cracks and holes do not affect movement.
            const auto & objects = Maps::getObjectsByGroup( ObjectGroup::LANDSCAPE_MISCELLANEOUS );
            std::vector<int32_t> decorations;
            for ( size_t i = 0; i < objects.size(); ++i ) {
                const auto & parts = objects[i].groundLevelParts;
                if ( objects[i].topLevelParts.empty() && parts.size() <= 4 && std::all_of( parts.begin(), parts.end(), []( const auto & part ) {
                         return part.layerType == Maps::TERRAIN_LAYER && part.icnType == MP2::OBJ_ICN_TYPE_OBJNCRCK;
                     } ) ) {
                    decorations.push_back( static_cast<int32_t>( i ) );
                }
            }

            if ( decorations.empty() ) {
                return;
            }

            for ( const Room & room : _rooms ) {
                if ( !room.isPresent ) {
                    continue;
                }

                for ( int32_t i = random( 0, 2 ); i > 0; --i ) {
                    const int32_t objectIndex = Rand::GetWithGen( decorations, _gen );
                    const fheroes2::Point place{ random( room.area.x, room.area.x + room.area.width - 1 ), random( room.area.y, room.area.y + room.area.height - 1 ) };
                    const auto & parts = objects[objectIndex].groundLevelParts;

                    if ( std::all_of( parts.begin(), parts.end(), [this, &place]( const auto & part ) { return isFreeFloor( place + part.tileOffset ); } ) ) {
                        addObject( ObjectGroup::LANDSCAPE_MISCELLANEOUS, objectIndex, place );
                    }
                }
            }
        }

        void fillMap()
        {
            Maps::Map_Format::MapFormat & map = _floor.map;

            for ( size_t i = 0; i < map.tiles.size(); ++i ) {
                if ( _isWall[i] ) {
                    map.tiles[i].terrainIndex = Maps::Ground::STONE_WALL_IMAGE_INDEX;
                }
                else {
                    // These are clean images without cracks and stones. Flipping makes the pattern less noticeable.
                    map.tiles[i].terrainIndex = static_cast<uint16_t>( random( wastelandCleanStart, wastelandCleanEnd ) );
                    map.tiles[i].terrainFlags = static_cast<uint8_t>( random( 0, 3 ) );
                }
            }

            map.availablePlayerColors = static_cast<PlayerColorsSet>( PlayerColor::BLUE );
            map.humanPlayerColors = map.availablePlayerColors;
            map.computerPlayerColors = 0;
            map.playerRace[0] = static_cast<uint16_t>( _config.race );

            map.victoryConditionType = Maps::FileInfo::VICTORY_DEFEAT_EVERYONE;
            map.lossConditionType = Maps::FileInfo::LOSS_EVERYTHING;
        }

        static constexpr int32_t wastelandCleanStart{ Maps::Ground::WASTELAND_START_IMAGE_INDEX + 38 };
        static constexpr int32_t wastelandCleanEnd{ wastelandCleanStart + 7 };
    };
}

namespace Dungeon
{
    Floor generateFloor( const FloorConfig & config )
    {
        // Most of the attempts are successful, so this loop is very short.
        for ( uint32_t attempt = 0; attempt < 10000; ++attempt ) {
            Floor floor;
            FloorBuilder builder( config, config.seed + attempt * 7919U );
            if ( builder.build( floor ) ) {
                return floor;
            }
        }

        assert( 0 );
        return {};
    }
}
