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

#include "dungeon_save.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <ctime>
#include <iterator>
#include <optional>

#include "rand.h"
#include "system.h"

namespace
{
    using namespace Dungeon;

    constexpr std::array<uint8_t, 4> fileMark{ 'D', 'R', 'U', 'N' };
    // Must be changed together with the format of the file. Changes of the rules do not matter: they are found by checksums.
    constexpr uint8_t formatVersion{ 4 };

    // Nobody plays that long.
    constexpr size_t maxFileSize{ 16 * 1024 * 1024 };

    constexpr size_t checksumSize{ 4 };

    // FNV-1a.
    class Checksum
    {
    public:
        template <typename T>
        void add( const T value )
        {
            // Numbers are never bigger than 32 bits here.
            _value = ( _value ^ static_cast<uint32_t>( value ) ) * 16777619U;
            _value ^= _value >> 15;
        }

        void add( const Pos & pos )
        {
            add( pos.x );
            add( pos.y );
        }

        void add( const Actor & actor )
        {
            add( actor.id );
            add( actor.monsterId );
            add( actor.kind );
            add( actor.pos );
            add( actor.facing );
            add( actor.hp );
            add( actor.maxHp );
            add( actor.damage );
            for ( const int16_t turns : actor.statuses ) {
                add( turns );
            }
            add( actor.isAwake );
            add( actor.isElite );
            add( actor.isAlly );
            add( actor.trait );
            add( actor.guard );
            add( actor.timer );
            add( actor.phase );
            add( actor.memory );
            add( actor.intent.type );
            add( actor.intent.damage );
            for ( const Pos & pos : actor.intent.tiles ) {
                add( pos );
            }
        }

        uint32_t get() const
        {
            return _value;
        }

    private:
        uint32_t _value{ 2166136261U };
    };

    void write32( std::vector<uint8_t> & data, const uint32_t value )
    {
        for ( uint32_t shift = 0; shift < 32; shift += 8 ) {
            data.push_back( static_cast<uint8_t>( value >> shift ) );
        }
    }

    // Reads bytes one after another. Everything after the end is zero.
    class Reader
    {
    public:
        explicit Reader( const std::vector<uint8_t> & data )
            : _data( data )
        {
            // Do nothing.
        }

        uint8_t read8()
        {
            const uint8_t value = _position < _data.size() ? _data[_position] : uint8_t{ 0 };
            ++_position;
            return value;
        }

        uint32_t read32()
        {
            uint32_t value = 0;
            for ( uint32_t shift = 0; shift < 32; shift += 8 ) {
                value |= static_cast<uint32_t>( read8() ) << shift;
            }
            return value;
        }

        size_t getPosition() const
        {
            return _position;
        }

        // False if there was not enough data.
        bool isValid() const
        {
            return _position <= _data.size();
        }

        bool has( const size_t size ) const
        {
            return _position + size <= _data.size();
        }

    private:
        const std::vector<uint8_t> & _data;
        size_t _position{ 0 };
    };

    uint32_t getChecksum( const std::vector<uint8_t> & data, const size_t size )
    {
        Checksum checksum;
        for ( size_t i = 0; i < size; ++i ) {
            checksum.add( data[i] );
        }
        return checksum.get();
    }

    constexpr size_t actionSize{ 2 };

    // The first byte is the type and the value, the second one is the direction.
    std::vector<uint8_t> packAction( const Action & action )
    {
        const auto direction = std::find( directions8.begin(), directions8.end(), action.direction );
        const size_t directionIndex = direction != directions8.end() ? static_cast<size_t>( direction - directions8.begin() ) + 1 : 0;
        assert( directionIndex != 0 || action.direction == Pos{} );
        assert( action.value >= 0 && action.value < 16 );

        std::vector<uint8_t> packed{ static_cast<uint8_t>( static_cast<size_t>( action.type ) | ( action.isFree ? 8U : 0U ) | ( static_cast<size_t>( action.value ) << 4 ) ),
                                     static_cast<uint8_t>( directionIndex ) };
        if ( action.type == ActionType::STRIKE ) {
            // No floor is so big.
            assert( std::abs( action.offset.x ) < 128 && std::abs( action.offset.y ) < 128 );
            packed.push_back( static_cast<uint8_t>( action.offset.x + 128 ) );
            packed.push_back( static_cast<uint8_t>( action.offset.y + 128 ) );
        }
        return packed;
    }

    std::optional<Action> unpackAction( Reader & reader )
    {
        const uint8_t packed = reader.read8();
        const size_t directionIndex = reader.read8();
        const uint8_t type = packed & 7;
        const bool isFree = ( packed & 8 ) != 0;
        const int32_t value = packed >> 4;
        if ( type >= static_cast<uint8_t>( ActionType::COUNT ) || directionIndex > directions8.size() || value >= static_cast<int32_t>( Consumable::COUNT ) ) {
            return {};
        }

        Action action{ static_cast<ActionType>( type ), directionIndex == 0 ? Pos{} : directions8[directionIndex - 1], value, isFree, {} };
        if ( action.type == ActionType::STRIKE ) {
            action.offset.x = static_cast<int32_t>( reader.read8() ) - 128;
            action.offset.y = static_cast<int32_t>( reader.read8() ) - 128;
        }
        return action;
    }

    void writeData( std::ofstream & file, const std::vector<uint8_t> & data )
    {
        file.write( reinterpret_cast<const char *>( data.data() ), static_cast<std::streamsize>( data.size() ) );
        // Even a crash of the game must not lose this.
        file.flush();
    }

    void deleteFile( const std::string & path )
    {
        if ( System::IsFile( path ) ) {
            System::Unlink( path );
        }
    }
}

uint32_t Dungeon::getChecksum( World & world )
{
    Checksum checksum;

    checksum.add( world.depth );
    checksum.add( world.state );
    checksum.add( world.usedRooms );
    checksum.add( world.hero );

    for ( const Actor & enemy : world.enemies ) {
        checksum.add( enemy );
    }

    for ( const OwnedItem & item : world.items ) {
        checksum.add( item.itemId );
        checksum.add( item.counter );
    }

    for ( const int32_t value : world.consumables ) {
        checksum.add( value );
    }

    for ( const int32_t value :
          { world.gold, world.keys, world.torch, world.abilityCooldown, world.shield, world.sacrificedHealth, world.bonusDamage, world.combo, world.comboTurns } ) {
        checksum.add( value );
    }

    for ( const int32_t value : { world.run.turns, world.run.kills, world.run.goldCollected, world.run.damageDealt, world.run.damageTaken, world.run.bestCombo } ) {
        checksum.add( value );
    }

    for ( const Bomb & bomb : world.bombs ) {
        checksum.add( bomb.pos );
        checksum.add( bomb.turns );
    }

    for ( const Fixture & fixture : world.floor.fixtures ) {
        checksum.add( fixture.type );
        checksum.add( fixture.pos );
        checksum.add( fixture.value );
        checksum.add( fixture.isAsked );
    }

    for ( const Pickup & pickup : world.floor.pickups ) {
        checksum.add( pickup.type );
        checksum.add( pickup.pos );
        checksum.add( pickup.value );
        checksum.add( pickup.itemId );
        checksum.add( pickup.goldPrice );
        checksum.add( pickup.healthPrice );
    }

    for ( const Room & room : world.floor.rooms ) {
        checksum.add( room.isEntered );
        checksum.add( room.isCleared );
        checksum.add( room.wavesLeft );
        checksum.add( room.trialTurns );
    }

    for ( const Cell & cell : world.floor.cells ) {
        checksum.add( static_cast<uint32_t>( cell.type ) | ( static_cast<uint32_t>( cell.variant ) << 8 ) | ( static_cast<uint32_t>( cell.torch ) << 16 )
                      | ( cell.isExplored ? 1U << 24 : 0U ) | ( cell.isVisible ? 1U << 25 : 0U ) );
        checksum.add( static_cast<uint32_t>( cell.fire ) | ( static_cast<uint32_t>( cell.poison ) << 8 ) | ( static_cast<uint32_t>( cell.ice ) << 16 ) );
    }

    // The next random number is the best sign that everything goes the same way. The generator of the world stays untouched.
    Rand::PCG32 generator = world.generator();
    checksum.add( generator() );

    return checksum.get();
}

std::string Dungeon::getUserFilePath( const std::string & name )
{
    return System::concatPath( System::GetConfigDirectory( "fheroes2" ), name );
}

std::string Dungeon::getSaveFilePath()
{
    return getUserFilePath( "fheroes2_dungeon.save" );
}

Dungeon::RunSetup Dungeon::getDailySetup()
{
    const tm today = System::GetTM( std::time( nullptr ) );

    RunSetup setup;
    setup.date = ( today.tm_year + 1900 ) * 10000 + ( today.tm_mon + 1 ) * 100 + today.tm_mday;

    Rand::PCG32 generator( static_cast<uint64_t>( setup.date ) );
    setup.heroType = static_cast<HeroType>( generator() % static_cast<uint32_t>( HeroType::COUNT ) );
    setup.seed = generator();

    return setup;
}

Dungeon::SavedRun::SavedRun( const RunSetup & setup, std::string path )
    : _setup( setup )
    , _world( std::make_unique<World>( setup.heroType, setup.seed, setup.lockedItems ) )
    , _path( std::move( path ) )
{
    if ( _path.empty() ) {
        _events = _world->takeEvents();
        return;
    }

    std::vector<uint8_t> data( fileMark.begin(), fileMark.end() );
    data.push_back( formatVersion );
    data.push_back( static_cast<uint8_t>( setup.heroType ) );
    write32( data, setup.seed );
    write32( data, static_cast<uint32_t>( setup.date ) );
    write32( data, static_cast<uint32_t>( setup.lockedItems.size() ) );
    for ( const int32_t itemId : setup.lockedItems ) {
        write32( data, static_cast<uint32_t>( itemId ) );
    }
    write32( data, ::getChecksum( data, data.size() ) );
    write32( data, Dungeon::getChecksum( *_world ) );

    _events = _world->takeEvents();

    // The game works without this file as well, for example if the disk is full.
    _file.open( _path, std::ios::binary | std::ios::trunc );
    writeData( _file, data );
}

std::unique_ptr<Dungeon::SavedRun> Dungeon::SavedRun::load( LoadResult & result, const std::string & path )
{
    result = LoadResult::NOTHING;

    if ( !System::IsFile( path ) ) {
        return {};
    }

    result = LoadResult::UNUSABLE;

    std::vector<uint8_t> data;
    {
        std::ifstream file( path, std::ios::binary | std::ios::ate );
        const std::streamoff size = file ? static_cast<std::streamoff>( file.tellg() ) : 0;
        if ( size > 0 && static_cast<size_t>( size ) <= maxFileSize ) {
            data.resize( static_cast<size_t>( size ) );
            file.seekg( 0 );
            file.read( reinterpret_cast<char *>( data.data() ), size );
            data.resize( static_cast<size_t>( std::max<std::streamsize>( file.gcount(), 0 ) ) );
        }
    }

    std::unique_ptr<SavedRun> run( new SavedRun() );
    run->_path = path;
    if ( !run->_replay( data ) ) {
        deleteFile( path );
        return {};
    }

    result = LoadResult::LOADED;
    return run;
}

bool Dungeon::SavedRun::_replay( const std::vector<uint8_t> & data )
{
    Reader reader( data );

    if ( !std::all_of( fileMark.begin(), fileMark.end(), [&reader]( const uint8_t byte ) { return reader.read8() == byte; } ) || reader.read8() != formatVersion ) {
        return false;
    }

    const uint8_t heroType = reader.read8();
    _setup.seed = reader.read32();
    _setup.date = static_cast<int32_t>( reader.read32() );

    const uint32_t lockedCount = reader.read32();
    for ( uint32_t i = 0; i < lockedCount && reader.isValid(); ++i ) {
        _setup.lockedItems.push_back( static_cast<int32_t>( reader.read32() ) );
    }

    const size_t headerSize = reader.getPosition();
    if ( reader.read32() != ::getChecksum( data, std::min( headerSize, data.size() ) ) || !reader.isValid() || heroType >= static_cast<uint8_t>( HeroType::COUNT ) ) {
        return false;
    }
    _setup.heroType = static_cast<HeroType>( heroType );

    _world = std::make_unique<World>( _setup.heroType, _setup.seed, _setup.lockedItems );

    if ( reader.read32() != Dungeon::getChecksum( *_world ) || !reader.isValid() ) {
        return false;
    }

    // The last action is incomplete if the game crashed during this turn. It is better not to repeat it.
    size_t validSize = reader.getPosition();
    while ( reader.has( actionSize + checksumSize ) ) {
        const std::optional<Action> action = unpackAction( reader );
        if ( !action ) {
            return false;
        }

        _world->act( *action );
        _tracker.update( *_world, _world->takeEvents() );

        if ( reader.read32() != Dungeon::getChecksum( *_world ) ) {
            return false;
        }

        validSize = reader.getPosition();
    }

    if ( _world->state != RunState::PLAYING ) {
        return false;
    }

    if ( validSize == data.size() ) {
        _file.open( _path, std::ios::binary | std::ios::app );
    }
    else {
        _file.open( _path, std::ios::binary | std::ios::trunc );
        writeData( _file, { data.begin(), std::next( data.begin(), static_cast<ptrdiff_t>( validSize ) ) } );
    }

    return true;
}

bool Dungeon::SavedRun::act( const Action & action )
{
    // If the game crashes now, this action will have no checksum.
    if ( !isTest() ) {
        writeData( _file, packAction( action ) );
    }

    const bool isDone = _world->act( action );

    std::vector<Event> events = _world->takeEvents();
    _tracker.update( *_world, events );
    std::move( events.begin(), events.end(), std::back_inserter( _events ) );

    if ( _world->state != RunState::PLAYING ) {
        remove();
        return isDone;
    }

    if ( isTest() ) {
        return isDone;
    }

    std::vector<uint8_t> data;
    write32( data, Dungeon::getChecksum( *_world ) );
    writeData( _file, data );

    return isDone;
}

void Dungeon::SavedRun::remove()
{
    if ( !_file.is_open() ) {
        return;
    }

    _file.close();
    deleteFile( _path );
}

void Dungeon::SavedRun::makeTest()
{
    if ( _file.is_open() ) {
        _file.close();
    }
    _path.clear();
}

void Dungeon::SavedRun::collectEvents()
{
    std::vector<Event> events = _world->takeEvents();
    _tracker.update( *_world, events );
    std::move( events.begin(), events.end(), std::back_inserter( _events ) );
}
