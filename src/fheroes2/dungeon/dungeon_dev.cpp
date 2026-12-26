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

#include "dungeon_dev.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "battle_animation.h"
#include "cursor.h"
#include "dungeon_canvas.h"
#include "dungeon_enemies.h"
#include "dungeon_gallery.h"
#include "dungeon_heroes.h"
#include "dungeon_items.h"
#include "dungeon_map.h"
#include "dungeon_map_rooms.h"
#include "dungeon_records.h"
#include "dungeon_selftest.h"
#include "dungeon_view.h"
#include "dungeon_world.h"
#include "game_assets.h"
#include "icn.h"
#include "image.h"
#include "image_palette.h"
#include "math_base.h"
#include "monster_anim.h"
#include "monster_info.h"
#include "rand.h"
#include "timing.h"
#include "translations.h"
#include "ui_text.h"

// Texts of this panel are not translated: it is a tool and not a part of the game.
namespace
{
    using namespace Dungeon;

    using fheroes2::FontColor;
    using fheroes2::FontSize;
    using fheroes2::FontType;
    using fheroes2::Image;
    using fheroes2::Key;
    using fheroes2::Point;
    using fheroes2::Rect;

    // ---------------------------------------------------------------- Drawing: the same look as other menus have

    constexpr uint8_t colorBlack{ 36 };
    // It looks the same. Only changed pixels of the canvas are shown above the floor.
    constexpr uint8_t colorOtherBlack{ 0 };
    constexpr uint8_t colorGoldBright{ 111 };
    constexpr uint8_t colorGold{ 117 };
    constexpr uint8_t colorGoldDark{ 124 };
    constexpr uint8_t colorRed{ 187 };

    Rect clip( const Image & image, const Rect & area )
    {
        const int32_t x = std::max( area.x, 0 );
        const int32_t y = std::max( area.y, 0 );
        return { x, y, std::max( std::min( area.x + area.width, image.width() ) - x, 0 ), std::max( std::min( area.y + area.height, image.height() ) - y, 0 ) };
    }

    template <typename Function>
    void changePixels( Image & image, const Rect & area, const Function & function )
    {
        const Rect roi = clip( image, area );
        for ( int32_t y = roi.y; y < roi.y + roi.height; ++y ) {
            uint8_t * line = image.image() + static_cast<ptrdiff_t>( y ) * image.width() + roi.x;
            for ( int32_t x = 0; x < roi.width; ++x ) {
                const uint8_t color = function( line[x] );
                line[x] = color == colorBlack && line[x] == colorBlack ? colorOtherBlack : color;
            }
        }
    }

    void fill( Image & image, const Rect & area, const uint8_t color )
    {
        changePixels( image, area, [color]( const uint8_t ) { return color; } );
    }

    // The strength is in percents, 100 is black.
    void darken( Image & image, const Rect & area, const int32_t strength )
    {
        static std::map<int32_t, std::array<uint8_t, 256>> tables;

        const auto [iter, isNew] = tables.try_emplace( strength );
        std::array<uint8_t, 256> & table = iter->second;
        if ( isNew ) {
            const fheroes2::RGB * palette = fheroes2::getRGBGamePalette();
            const auto mix = [strength]( const uint8_t value ) { return static_cast<uint8_t>( value * 4 * ( 100 - strength ) / 100 ); };
            for ( size_t i = 0; i < table.size(); ++i ) {
                table[i] = fheroes2::GetColorId( mix( palette[i].r ), mix( palette[i].g ), mix( palette[i].b ) );
            }
        }

        changePixels( image, area, [&table]( const uint8_t color ) { return table[color]; } );
    }

    void drawFrame( Image & image, const Rect & area, const uint8_t color )
    {
        fill( image, { area.x, area.y, area.width, 1 }, color );
        fill( image, { area.x, area.y + area.height - 1, area.width, 1 }, color );
        fill( image, { area.x, area.y, 1, area.height }, color );
        fill( image, { area.x + area.width - 1, area.y, 1, area.height }, color );
    }

    void drawPanel( Image & image, const Rect & area )
    {
        darken( image, area, 82 );
        drawFrame( image, area, colorBlack );
        drawFrame( image, { area.x + 1, area.y + 1, area.width - 2, area.height - 2 }, colorGoldDark );
    }

    void drawStoneButton( Image & image, const Rect & area, const bool isSelected, const bool isOn )
    {
        const Image & stone = Assets::getImage( ICN::STONEBAK_EVIL, 0 );
        for ( int32_t x = 0; x < area.width; x += 400 ) {
            fheroes2::Copy( stone, ( area.x + x ) % 100, area.y % 100, image, area.x + x, area.y, std::min( area.width - x, 400 ), area.height );
        }
        darken( image, area, isSelected ? 15 : 50 );
        drawFrame( image, area, colorBlack );
        drawFrame( image, { area.x + 1, area.y + 1, area.width - 2, area.height - 2 }, isSelected ? colorGoldBright : colorGoldDark );
        if ( isOn ) {
            fill( image, { area.x + 3, area.y + area.height - 5, area.width - 6, 2 }, colorGoldBright );
        }
    }

    int32_t getTextWidth( const std::string & text, const FontType font )
    {
        return fheroes2::Text( text, font ).width();
    }

    void drawText( Image & image, const std::string & text, const FontType font, const int32_t x, const int32_t y, const int32_t maxWidth )
    {
        if ( text.empty() || maxWidth <= 0 ) {
            return;
        }

        fheroes2::Text object( text, font );
        if ( object.width() > maxWidth ) {
            object.fitToOneRow( maxWidth );
        }
        object.draw( x, y, image );
    }

    std::vector<std::string> splitText( const std::string & text, const FontType font, const int32_t maxWidth )
    {
        std::vector<std::string> lines;
        std::string line;

        for ( size_t position = 0; position < text.size(); ) {
            const size_t end = std::min( text.find( ' ', position ), text.size() );
            const std::string word = text.substr( position, end - position );
            position = end + 1;

            const std::string longer = line.empty() ? word : line + ' ' + word;
            if ( line.empty() || getTextWidth( longer, font ) <= maxWidth ) {
                line = longer;
                continue;
            }

            lines.push_back( line );
            line = word;
        }

        if ( !line.empty() ) {
            lines.push_back( line );
        }
        return lines;
    }

    const Image & getArtifactImage( const int32_t itemId )
    {
        return Assets::getImage( ICN::ARTFX, static_cast<uint32_t>( std::max( getItem( itemId ).artifactId - 1, 0 ) ) );
    }

    constexpr int32_t pictureSize{ 40 };

    // A standing creature which fits into a square.
    const Image & getCreatureImage( const int32_t monsterId )
    {
        static std::map<int32_t, Image> images;

        const auto [iter, isNew] = images.try_emplace( monsterId );
        Image & image = iter->second;
        if ( isNew ) {
            const AnimationReference reference( monsterId );
            const std::vector<int> & frames = reference.getAnimationVector( Monster_Info::STATIC );
            const fheroes2::Sprite & sprite
                = Assets::getImage( fheroes2::getMonsterData( monsterId ).icnId, static_cast<uint32_t>( frames.empty() ? 0 : std::max( frames.front(), 0 ) ) );
            const int32_t size = std::max( { sprite.width(), sprite.height(), pictureSize } );
            image.resize( std::max( sprite.width() * pictureSize / size, 1 ), std::max( sprite.height() * pictureSize / size, 1 ) );
            image.reset();
            fheroes2::Resize( sprite, image );
        }
        return image;
    }

    // ---------------------------------------------------------------- Elements

    enum class Page : uint8_t
    {
        HERO,
        ARTIFACTS,
        MONSTERS,
        DUNGEON,
        TILES,
        GALLERY,
        CLOCK,
        SELF_TEST,

        COUNT
    };

    constexpr size_t pageCount{ static_cast<size_t>( Page::COUNT ) };

    const char * getPageName( const Page page )
    {
        switch ( page ) {
        case Page::HERO:
            return "Hero";
        case Page::ARTIFACTS:
            return "Artifacts";
        case Page::MONSTERS:
            return "Monsters";
        case Page::DUNGEON:
            return "Dungeon";
        case Page::TILES:
            return "Tiles";
        case Page::GALLERY:
            return "Gallery";
        case Page::CLOCK:
            return "Clock";
        case Page::SELF_TEST:
            return "Self-test";
        default:
            break;
        }
        return "";
    }

    enum class Kind : uint8_t
    {
        // The name of a group of buttons.
        TITLE,
        BUTTON,
        // A big button with a picture and a description.
        ENTRY,
        // Left and right keys change the value.
        SLIDER,
        // A line which does nothing.
        TEXT
    };

    struct Widget
    {
        Kind kind{ Kind::BUTTON };
        std::string name;
        // It is shown at the bottom, for entries it is a part of them.
        std::string text;
        std::function<void()> action;
        bool isOn{ false };
        const Image * picture{ nullptr };

        // For sliders: the value is from 0 to 1.
        double value{ 0 };
        double step{ 0.1 };
        std::function<void( double )> onValue;

        // Digits can be entered while it is selected.
        bool isInput{ false };

        // Inside of the page.
        Rect area;

        bool isSelectable() const
        {
            return kind != Kind::TITLE && kind != Kind::TEXT;
        }
    };

    constexpr int32_t rowHeight{ 23 };
    constexpr int32_t rowGap{ 4 };
    constexpr int32_t titleWidth{ 80 };

    // ---------------------------------------------------------------- Changes of the world

    // Free tiles around the hero, the closest ones go first.
    std::vector<Pos> getPlaces( World & world, const Actor & actor, const int32_t minDistance )
    {
        std::vector<Pos> places;
        for ( int32_t range = 1; range <= 8; ++range ) {
            for ( int32_t y = -range; y <= range; ++y ) {
                for ( int32_t x = -range; x <= range; ++x ) {
                    const Pos pos = world.hero.pos + Pos{ x, y };
                    if ( getRange( world.hero.pos, pos ) == range && getDistance( world.hero.pos, pos ) >= minDistance && world.isFree( pos, actor )
                         && !world.isOpaque( pos ) && world.floor.at( pos ).type != TileType::CHASM && world.hasLineOfSight( world.hero.pos, pos ) ) {
                        places.push_back( pos );
                    }
                }
            }
        }
        return places;
    }

    struct SpawnOptions
    {
        int32_t amount{ 1 };
        Trait trait{ Trait::NONE };
        bool isAsleep{ false };
        bool isAlly{ false };
    };

    // Returns the number of new creatures.
    int32_t spawn( World & world, const int32_t kind, const SpawnOptions & options )
    {
        Actor actor = makeEnemy( kind, world.depth );
        actor.isAwake = !options.isAsleep;
        actor.isAlly = options.isAlly;
        if ( options.trait != Trait::NONE && !actor.isBoss ) {
            makeElite( actor );
            actor.trait = options.trait;
            actor.isFireproof = makeEnemy( kind, world.depth ).isFireproof || options.trait == Trait::FIERY;
        }

        const std::vector<Pos> places = getPlaces( world, actor, 2 );
        const int32_t count = std::min( options.amount, static_cast<int32_t>( places.size() ) );
        for ( int32_t i = 0; i < count; ++i ) {
            actor.pos = places[static_cast<size_t>( i )];
            actor.facing = getDirection( actor.pos, world.hero.pos );
            world.addEnemy( actor );
        }
        return count;
    }

    // The hero appears at the door of the room, or inside if the door cannot be used.
    bool goToRoom( World & world, const RoomType type )
    {
        for ( const Room & room : world.floor.rooms ) {
            if ( room.type != type ) {
                continue;
            }

            for ( const Pos & door : room.doors ) {
                if ( world.floor.at( door ).type == TileType::DOORWAY && world.isFree( door, world.hero ) ) {
                    world.teleport( world.hero, door );
                    return true;
                }
            }

            const Pos center{ room.x + room.width / 2, room.y + room.height / 2 };
            Pos best{ -1, -1 };
            for ( int32_t y = room.y; y < room.y + room.height; ++y ) {
                for ( int32_t x = room.x; x < room.x + room.width; ++x ) {
                    const Pos pos{ x, y };
                    const TileType tile = world.floor.at( pos ).type;
                    if ( ( tile == TileType::FLOOR || tile == TileType::DOORWAY ) && world.isFree( pos, world.hero )
                         && std::none_of( world.floor.pickups.begin(), world.floor.pickups.end(), [&pos]( const Pickup & pickup ) { return pickup.pos == pos; } )
                         && ( best.x < 0 || getDistance( center, pos ) > getDistance( center, best ) ) ) {
                        best = pos;
                    }
                }
            }
            if ( best.x >= 0 ) {
                world.teleport( world.hero, best );
                return true;
            }
        }
        return world.floor.at( world.hero.pos ).room >= 0 && world.floor.rooms[static_cast<size_t>( world.floor.at( world.hero.pos ).room )].type == type;
    }

    // Makes new floors until there is one that the player needs.
    template <typename Condition>
    bool findFloor( World & world, const int32_t depth, const Condition & isGood )
    {
        for ( int32_t i = 0; i < 150; ++i ) {
            world.takeEvents();
            world.usedRooms = 0;
            world.goToFloor( depth );
            if ( isGood( world.floor ) ) {
                return true;
            }
        }
        return false;
    }

    enum class Brush : uint8_t
    {
        FLOOR,
        WALL,
        CRACKED_WALL,
        WATER,
        CHASM,
        CRUMBLING,
        SPIKES,
        MOVING_SPIKES,
        FIRE,
        ETERNAL_FIRE,
        POISON,
        ICE,
        BOMB,
        KEG,
        CHEST,
        CURSED_CHEST,
        ARTIFACT,
        HEART,
        OIL,
        KEY,
        GOLD,
        IDOL,
        FORGE,
        SCROLL,
        CAGE,
        STATUE,
        STAIRS,

        COUNT
    };

    const char * getBrushName( const Brush brush )
    {
        static constexpr std::array<const char *, static_cast<size_t>( Brush::COUNT )> names{ "Floor",        "Wall",     "Cracked wall",  "Water",      "Chasm",
                                                                                              "Crumbling",    "Spikes",   "Moving spikes", "Fire",       "Eternal fire",
                                                                                              "Poison",       "Ice",      "Bomb",          "Powder keg", "Chest",
                                                                                              "Cursed chest", "Artifact", "Heart",         "Oil",        "Key",
                                                                                              "Gold",         "Idol",     "Forge",         "Scroll",     "Cage",
                                                                                              "Statue",       "Stairs" };
        return names[static_cast<size_t>( brush )];
    }

    bool isCreatureBlocked( const Brush brush )
    {
        return brush == Brush::WALL || brush == Brush::CRACKED_WALL || brush == Brush::KEG || brush == Brush::IDOL || brush == Brush::FORGE || brush == Brush::SCROLL
               || brush == Brush::CAGE || brush == Brush::STATUE;
    }

    // Returns false if it is impossible to change this tile.
    bool paint( World & world, const Pos & pos, const Brush brush )
    {
        // The outer border must stay closed.
        if ( pos.x < 1 || pos.y < 1 || pos.x >= world.floor.width - 1 || pos.y >= world.floor.height - 1 ) {
            return false;
        }
        Cell & cell = world.floor.at( pos );
        if ( cell.type == TileType::NOTHING || ( isCreatureBlocked( brush ) && world.getActorAt( pos ) != nullptr ) ) {
            return false;
        }

        // There is nothing below the last floor.
        if ( world.depth >= floorCount && ( brush == Brush::CHASM || brush == Brush::CRUMBLING || brush == Brush::STAIRS ) ) {
            return false;
        }

        const auto clear = [&world, &cell, &pos]( const TileType type ) {
            world.floor.fixtures.erase( std::remove_if( world.floor.fixtures.begin(), world.floor.fixtures.end(),
                                                        [&pos]( const Fixture & fixture ) { return fixture.pos == pos; } ),
                                        world.floor.fixtures.end() );
            cell.type = type;
            cell.variant = 0;
            cell.torch = WallTorch::NONE;
            cell.fire = 0;
            cell.poison = 0;
            cell.ice = 0;
        };
        const auto addPickup = [&world, &clear, &pos]( const PickupType type, const int32_t value ) {
            clear( TileType::FLOOR );
            Pickup pickup;
            pickup.type = type;
            pickup.pos = pos;
            pickup.value = value;
            if ( type == PickupType::ARTIFACT ) {
                pickup.itemId = getRandomItem( world );
                if ( pickup.itemId <= 0 ) {
                    return;
                }
            }
            world.addPickup( pickup );
        };
        const auto addFixture = [&world, &clear, &pos]( const FixtureType type ) {
            clear( TileType::OBJECT );
            Fixture fixture;
            fixture.type = type;
            fixture.pos = pos;
            if ( type == FixtureType::SCROLL ) {
                fixture.value = world.random( 0, static_cast<int32_t>( Scroll::COUNT ) - 1 );
            }
            else if ( type == FixtureType::CAGE || type == FixtureType::STATUE ) {
                std::vector<int32_t> kinds;
                for ( const EnemyInfo & info : getEnemies() ) {
                    if ( info.cost >= 4 && !info.isGhost && !info.isBoss ) {
                        kinds.push_back( info.kind );
                    }
                }
                fixture.value = kinds[static_cast<size_t>( world.random( 0, static_cast<int32_t>( kinds.size() ) - 1 ) )];
            }
            world.floor.fixtures.push_back( fixture );
        };

        switch ( brush ) {
        case Brush::FLOOR:
            clear( TileType::FLOOR );
            break;
        case Brush::WALL:
            clear( TileType::WALL );
            break;
        case Brush::CRACKED_WALL:
            clear( TileType::CRACKED_WALL );
            break;
        case Brush::WATER:
            clear( TileType::WATER );
            break;
        case Brush::CHASM:
            clear( TileType::CHASM );
            break;
        case Brush::CRUMBLING:
            clear( TileType::CRUMBLING );
            break;
        case Brush::SPIKES:
            clear( TileType::SPIKES );
            break;
        case Brush::MOVING_SPIKES:
            clear( TileType::SPIKES );
            cell.variant = 1;
            break;
        case Brush::STAIRS:
            clear( TileType::STAIRS );
            break;
        case Brush::FIRE:
            world.addFire( pos, 12 );
            break;
        case Brush::ETERNAL_FIRE:
            clear( TileType::FLOOR );
            cell.fire = eternalFire;
            break;
        case Brush::POISON:
            world.addPoison( pos, 12 );
            break;
        case Brush::ICE:
            cell.ice = 12;
            cell.fire = 0;
            break;
        case Brush::BOMB:
            world.bombs.push_back( { pos, 3, 1, 4 + world.depth, false, { -1, -1 } } );
            break;
        case Brush::KEG:
            addFixture( FixtureType::POWDER_KEG );
            break;
        case Brush::IDOL:
            addFixture( FixtureType::IDOL );
            break;
        case Brush::FORGE:
            addFixture( FixtureType::FORGE );
            break;
        case Brush::SCROLL:
            addFixture( FixtureType::SCROLL );
            break;
        case Brush::CAGE:
            addFixture( FixtureType::CAGE );
            break;
        case Brush::STATUE:
            addFixture( FixtureType::STATUE );
            break;
        case Brush::CHEST:
            addPickup( PickupType::CHEST, 1 );
            break;
        case Brush::CURSED_CHEST:
            addPickup( PickupType::CHEST, 2 );
            break;
        case Brush::ARTIFACT:
            addPickup( PickupType::ARTIFACT, 0 );
            break;
        case Brush::HEART:
            addPickup( PickupType::HEART, 3 );
            break;
        case Brush::OIL:
            addPickup( PickupType::OIL, 40 );
            break;
        case Brush::KEY:
            addPickup( PickupType::KEY, 1 );
            break;
        case Brush::GOLD:
            addPickup( PickupType::GOLD, 20 );
            break;
        default:
            assert( 0 );
            return false;
        }
        return true;
    }

    const char * getIntentName( const IntentType type )
    {
        static constexpr std::array<const char *, 5> names{ "nothing", "idle", "move", "ATTACK", "special" };
        return names[static_cast<size_t>( type )];
    }

    const char * getStatusName( const Status status )
    {
        static constexpr std::array<const char *, static_cast<size_t>( Status::COUNT )> names{ "Stun", "Frozen", "Burning", "Poison", "Fear", "Charm", "Mark" };
        return names[static_cast<size_t>( status )];
    }

    const char * getTileName( const TileType type )
    {
        static constexpr std::array<const char *, 13> names{ "rock",   "floor", "wall",   "cracked wall", "doorway",   "bars",  "locked door",
                                                             "stairs", "chasm", "spikes", "water",        "crumbling", "object" };
        return names[static_cast<size_t>( type )];
    }
}

struct Dungeon::DevPanel::Data
{
    SavedRun * run{ nullptr };
    View * view{ nullptr };

    bool isOpen{ false };
    bool isChanged{ false };
    std::optional<RunSetup> nextRun;

    // ------------------------ Settings that stay the same for the next run

    World::Cheats cheats;
    double speed{ 1 };
    double turnDuration{ 0 };
    bool isInfoShown{ false };
    SpawnOptions spawnOptions;
    Brush brush{ Brush::SPIKES };
    int32_t brushSize{ 1 };
    std::string seedText;

    // ------------------------ They do not touch the run

    std::unique_ptr<Gallery> gallery;
    std::unique_ptr<SelfTest> selfTest;
    bool isSelfTestRunning{ false };

    // ------------------------ The picture

    bool isPictureStopped{ false };
    // Requested by the player.
    double stepTime{ 0 };
    double pictureTime{ 0 };
    double clockTime{ 0 };
    // For the gallery.
    double stageTime{ 0 };

    fheroes2::Time loopTimer;
    fheroes2::Time drawTimer;
    fheroes2::Time frameTimer;
    double drawDuration{ 0 };
    double frameDuration{ 0 };

    // ------------------------ Elements

    Page page{ Page::HERO };
    std::vector<Widget> elements;
    std::array<size_t, pageCount> selected{};
    std::array<int32_t, pageCount> scroll{};
    std::string notice;
    int32_t contentHeight{ 0 };
    // Elements have to be made again.
    bool isOld{ true };
    Rect panel;
    Rect content;
    std::array<Rect, pageCount> tabs;
    fheroes2::Size canvasSize;
    Point cursor;

    World & world()
    {
        return run->getWorld();
    }

    size_t & selection()
    {
        return selected[static_cast<size_t>( page )];
    }

    int32_t & offset()
    {
        return scroll[static_cast<size_t>( page )];
    }

    // Every change makes it a test run.
    void change( const std::function<void( World & )> & function )
    {
        run->makeTest();
        function( world() );
        world().cheats = cheats;
        world().finishChanges();
        run->collectEvents();
        isChanged = true;
        isOld = true;
        if ( page == Page::DUNGEON ) {
            // A new floor becomes visible slowly.
            isPictureStopped = false;
        }
    }

    // ------------------------ Pages

    Widget & addTitle( const std::string & name )
    {
        elements.emplace_back();
        elements.back().kind = Kind::TITLE;
        elements.back().name = name;
        return elements.back();
    }

    Widget & addButton( const std::string & name, const std::string & text, std::function<void()> action, const bool isOn = false )
    {
        elements.emplace_back();
        Widget & element = elements.back();
        element.name = name;
        element.text = text;
        element.action = std::move( action );
        element.isOn = isOn;
        return element;
    }

    // The button changes the world.
    Widget & addChange( const std::string & name, const std::string & text, std::function<void( World & )> function, const bool isOn = false )
    {
        return addButton( name, text, [this, action = std::move( function )]() { change( action ); }, isOn );
    }

    void makeHeroPage();
    void makeArtifactsPage();
    void makeMonstersPage();
    void makeDungeonPage();
    void makeTilesPage();
    void makeGalleryPage();
    void makeClockPage();
    void makeSelfTestPage();

    void makeElements( const Image & canvas );
    void moveSelection( const Pos & direction );
    void showSelection();
    void activate( const Widget & element );
    void setPage( const Page newPage );

    void drawElement( Image & image, const Widget & element, const bool isSelected ) const;
    void drawInfo( Image & canvas );
};

void Dungeon::DevPanel::Data::makeHeroPage()
{
    const World & current = world();

    addTitle( "Health" );
    addChange(
        "God mode", "Blows are visible, but the hero does not lose health.", [this]( World & ) { cheats.isImmortal = !cheats.isImmortal; }, current.cheats.isImmortal );
    addChange( "Full", "All health.", []( World & w ) { w.heal( w.hero, w.hero.maxHp ); } );
    addChange( "1 health", "The next blow kills.", []( World & w ) { w.hero.hp = 1; } );
    addChange( "+5 max", "Current: " + std::to_string( current.hero.hp ) + " of " + std::to_string( current.hero.maxHp ), []( World & w ) {
        w.sacrificedHealth -= 5;
        w.updateStats();
    } );

    addTitle( "Fight" );
    addChange(
        "One-hit kills", "Everybody who is hurt by the hero dies, bosses as well.", [this]( World & ) { cheats.isOneHitKill = !cheats.isOneHitKill; },
        current.cheats.isOneHitKill );
    addChange( "+1 damage", "Current damage: " + std::to_string( current.stats.damage ), []( World & w ) {
        ++w.bonusDamage;
        w.updateStats();
    } );
    addChange( "Usual damage", "Without bonuses.", []( World & w ) {
        w.bonusDamage = 0;
        w.updateStats();
    } );

    addTitle( "Refill" );
    addChange( "Ability", "Space can be used at once.", []( World & w ) { w.abilityCooldown = 0; } );
    addChange( "Torch", "The torch is full.", []( World & w ) { w.addTorch( maxTorch ); } );
    addChange( "No torch", "The torch goes out.", []( World & w ) { w.addTorch( -maxTorch ); } );

    addTitle( "Things" );
    addChange( "+100 gold", "Current: " + std::to_string( current.gold ), []( World & w ) { w.gold += 100; } );
    addChange( "+1 key", "Current: " + std::to_string( current.keys ), []( World & w ) { ++w.keys; } );
    addChange( "+3 potions, bombs, crystals", "Keys 1, 2 and 3.", []( World & w ) {
        for ( int32_t & count : w.consumables ) {
            count = std::min( count + 3, 9 );
        }
    } );

    addTitle( "Creature" );
    for ( const HeroInfo & info : getHeroes() ) {
        addChange(
            _( info.name ), _( info.abilityDescription ),
            [type = info.type]( World & w ) {
                w.heroType = type;
                w.abilityCooldown = 0;
                w.updateStats();
                w.hero.hp = w.hero.maxHp;
            },
            current.heroType == info.type );
    }

    addTitle( "Status" );
    for ( const Status status : { Status::BURNING, Status::POISON, Status::FROZEN, Status::STUN, Status::MARK } ) {
        addChange( getStatusName( status ), "The hero gets it for 5 turns.", [status]( World & w ) { w.addStatus( w.hero, status, 5 ); }, current.hero.has( status ) );
    }
    addChange( "None", "The hero is healthy again.", []( World & w ) { w.hero.statuses = {}; } );
}

void Dungeon::DevPanel::Data::makeArtifactsPage()
{
    const World & current = world();

    addTitle( "All" );
    addChange( "Take all away", "The hero has " + std::to_string( current.items.size() ) + " artifacts.", []( World & w ) {
        w.items.clear();
        w.updateStats();
    } );
    addChange( "5 random", "Five more artifacts which the hero does not have.", []( World & w ) {
        for ( int32_t i = 0; i < 5; ++i ) {
            const int32_t itemId = getRandomItem( w );
            if ( itemId > 0 ) {
                w.addItem( itemId );
            }
        }
    } );
    addChange( "Give everything", "All artifacts at once.", []( World & w ) {
        for ( const ItemInfo & info : getItems() ) {
            if ( !info.isTransformation && !w.hasItem( info.id ) ) {
                w.addItem( info.id );
            }
        }
    } );

    addTitle( "Sets" );
    for ( const Family family : { Family::FIRE, Family::STORM, Family::ICE, Family::DEATH, Family::GOLD, Family::DRAGON } ) {
        const int32_t transformationId = getTransformation( family );
        if ( transformationId <= 0 ) {
            continue;
        }
        addChange(
            _( getFamilyName( family ) ), "Three artifacts of this family and the transformation: " + std::string( _( getItem( transformationId ).description ) ),
            [family]( World & w ) {
                for ( const ItemInfo & info : getItems() ) {
                    if ( info.family == family && !info.isTransformation && !w.hasItem( info.id ) && countFamily( w, family ) < transformationSize ) {
                        w.addItem( info.id );
                    }
                }
            },
            current.hasItem( transformationId ) );
    }

    for ( const ItemInfo & info : getItems() ) {
        std::string text = _( info.description );
        if ( info.family != Family::NONE ) {
            text = std::string( _( getFamilyName( info.family ) ) ) + ( info.isTransformation ? " transformation. " : ". " ) + text;
        }

        Widget & element = addChange(
            _( info.name ), text,
            [itemId = info.id]( World & w ) {
                const auto iter = std::find_if( w.items.begin(), w.items.end(), [itemId]( const OwnedItem & item ) { return item.itemId == itemId; } );
                if ( iter == w.items.end() ) {
                    w.addItem( itemId );
                    return;
                }

                w.items.erase( iter );
                const Family family = getItem( itemId ).family;
                if ( family != Family::NONE && countFamily( w, family ) < transformationSize ) {
                    w.items.erase( std::remove_if( w.items.begin(), w.items.end(),
                                                   [family]( const OwnedItem & item ) { return item.itemId == getTransformation( family ); } ),
                                   w.items.end() );
                }
                w.updateStats();
            },
            current.hasItem( info.id ) );
        element.kind = Kind::ENTRY;
        element.picture = &getArtifactImage( info.id );
    }
}

void Dungeon::DevPanel::Data::makeMonstersPage()
{
    const World & current = world();

    addTitle( "Amount" );
    for ( const int32_t amount : { 1, 2, 4, 8 } ) {
        addButton( std::to_string( amount ), "How many creatures appear at once.", [this, amount]() { spawnOptions.amount = amount; }, spawnOptions.amount == amount );
    }

    addTitle( "State" );
    addButton( "Asleep", "They wake up when they see the hero.", [this]() { spawnOptions.isAsleep = !spawnOptions.isAsleep; }, spawnOptions.isAsleep );
    addButton( "Friends", "They fight for the hero.", [this]() { spawnOptions.isAlly = !spawnOptions.isAlly; }, spawnOptions.isAlly );

    addTitle( "Elite" );
    addButton( "No", "Usual creatures.", [this]() { spawnOptions.trait = Trait::NONE; }, spawnOptions.trait == Trait::NONE );
    for ( const Trait trait : { Trait::EXPLOSIVE, Trait::SPLITTING, Trait::GUARDIAN, Trait::FIERY, Trait::SWIFT, Trait::BLINKING } ) {
        addButton( _( getTraitName( trait ) ), _( getTraitDescription( trait ) ), [this, trait]() { spawnOptions.trait = trait; }, spawnOptions.trait == trait );
    }

    addTitle( "All" );
    addChange( "Kill all", "Everybody on this floor dies.", []( World & w ) {
        const World::Cheats before = w.cheats;
        w.cheats.isOneHitKill = true;
        for ( Actor & enemy : w.enemies ) {
            if ( World::isHostile( enemy ) ) {
                Damage damage;
                damage.sourceId = heroId;
                damage.depth = maxChainDepth;
                w.hurt( enemy, damage );
            }
        }
        w.cheats = before;
    } );
    addChange( "Remove", "All creatures disappear without a fight.", []( World & w ) { w.enemies.clear(); } );
    addChange( "Wake up", "Everybody on this floor knows where the hero is.", []( World & w ) {
        for ( Actor & enemy : w.enemies ) {
            enemy.isAwake = true;
        }
    } );
    addChange( "Stand still", "Creatures do nothing.", [this]( World & ) { cheats.areEnemiesFrozen = !cheats.areEnemiesFrozen; }, current.cheats.areEnemiesFrozen );

    for ( const EnemyInfo & info : getEnemies() ) {
        const Actor actor = makeEnemy( info.kind, current.depth );
        const std::string numbers = std::to_string( actor.maxHp ) + " health, " + std::to_string( actor.damage ) + " damage. ";
        Widget & element = addChange( _( info.name ), numbers + _( info.description ), [this, kind = info.kind]( World & w ) {
            const int32_t count = spawn( w, kind, spawnOptions );
            notice = count > 0 ? std::to_string( count ) + " x " + _( getEnemy( kind ).name ) : std::string( "There is no place." );
        } );
        element.kind = Kind::ENTRY;
        element.isOn = info.isBoss;
        element.picture = &getCreatureImage( info.monsterId );
    }
}

void Dungeon::DevPanel::Data::makeDungeonPage()
{
    const World & current = world();

    addTitle( "Floor" );
    for ( int32_t depth = 1; depth <= floorCount; ++depth ) {
        addChange(
            std::to_string( depth ), "Another floor of this depth is made every time.",
            [depth]( World & w ) {
                w.usedRooms = 0;
                w.goToFloor( depth );
            },
            current.depth == depth );
    }
    addChange( "Next", "The same as the stairs.", []( World & w ) { w.goToFloor( w.depth + 1 ); } );

    addTitle( "Event" );
    static constexpr std::array<std::pair<FloorEvent, const char *>, 4> events{
        { { FloorEvent::DARKNESS, "Darkness" }, { FloorEvent::FLOOD, "Flood" }, { FloorEvent::INVASION, "Invasion" }, { FloorEvent::GOLD_RUSH, "Gold rush" } } };
    for ( const std::pair<FloorEvent, const char *> & event : events ) {
        addChange(
            event.second, "A new floor where this happens.",
            [this, type = event.first]( World & w ) {
                const int32_t depth = std::clamp( w.depth, 2, floorCount - 1 );
                w.eventDepth = depth;
                if ( !findFloor( w, depth, [type]( const Floor & floor ) { return floor.event == type; } ) ) {
                    notice = "It does not happen on this floor.";
                }
            },
            current.floor.event == event.first );
    }

    addTitle( "Room" );
    static constexpr std::array<std::pair<RoomType, const char *>, 16> rooms{ { { RoomType::SHOP, "Shop" },
                                                                                { RoomType::ARENA, "Arena" },
                                                                                { RoomType::TREASURE, "Treasure" },
                                                                                { RoomType::BOSS, "Boss" },
                                                                                { RoomType::ALTAR, "Altar" },
                                                                                { RoomType::VAULT, "Vault" },
                                                                                { RoomType::SECRET, "Secret" },
                                                                                { RoomType::STAIRS, "Stairs" },
                                                                                { RoomType::GAMBLING, "Gambling" },
                                                                                { RoomType::CURSE, "Curse" },
                                                                                { RoomType::PRISON, "Prison" },
                                                                                { RoomType::DUEL, "Duel" },
                                                                                { RoomType::CRUMBLING, "Crumbling" },
                                                                                { RoomType::LIBRARY, "Library" },
                                                                                { RoomType::FORGE, "Forge" },
                                                                                { RoomType::START, "Start" } } };
    for ( const std::pair<RoomType, const char *> & room : rooms ) {
        const bool isHere = std::any_of( current.floor.rooms.begin(), current.floor.rooms.end(), [&room]( const Room & other ) { return other.type == room.first; } );
        addChange(
            room.second, isHere ? "It is on this floor." : "There is no such room here, so a new floor will be made.",
            [this, type = room.first]( World & w ) {
                const auto hasRoom = [type]( const Floor & floor ) {
                    return std::any_of( floor.rooms.begin(), floor.rooms.end(), [type]( const Room & r ) { return r.type == type; } );
                };
                bool isFound = hasRoom( w.floor );
                // Some rooms exist only on some floors.
                for ( int32_t i = 0; i < floorCount && !isFound; ++i ) {
                    const int32_t depth = ( w.depth - 1 + ( i > 0 ? 1 : 0 ) ) % floorCount + 1;
                    isFound = findFloor( w, depth, hasRoom );
                }
                if ( !isFound || !goToRoom( w, type ) ) {
                    notice = "This room was not found.";
                }
            },
            isHere );
    }

    addTitle( "Map" );
    addChange( "Reveal", "The whole floor is on the map.", []( World & w ) {
        for ( Cell & cell : w.floor.cells ) {
            cell.isExplored = cell.isExplored || cell.type != TileType::NOTHING;
        }
    } );
    addChange( "Open doors", "Locked doors, bars and cracked walls.", []( World & w ) {
        for ( Cell & cell : w.floor.cells ) {
            if ( cell.type == TileType::LOCKED_DOOR || cell.type == TileType::CLOSED_BARS || cell.type == TileType::CRACKED_WALL ) {
                cell.type = TileType::DOORWAY;
            }
        }
    } );

    addTitle( "Seed" );
    const auto start = [this]( const uint32_t seed ) {
        RunSetup setup = run->getSetup();
        setup.heroType = world().heroType;
        setup.seed = seed;
        setup.date = 0;
        nextRun = setup;
    };
    const auto startEntered = [this, start]() {
        if ( seedText.empty() ) {
            notice = "Type the number first.";
            return;
        }
        start( static_cast<uint32_t>( std::strtoull( seedText.c_str(), nullptr, 10 ) ) );
        // Digits choose pages again.
        selection() = 0;
    };
    addButton( seedText.empty() ? "type a number" : seedText + "_", "Type digits, Backspace deletes them, Enter starts a test run with this seed.", startEntered ).isInput
        = true;
    addButton( "Start it", "A test run with the entered seed.", startEntered );
    addButton( "This one again", "The seed of this run is " + std::to_string( run->getSetup().seed ) + ".", [this, start]() { start( run->getSetup().seed ); } );
    addButton( "Random", "A test run with a new seed.", [start]() { start( Rand::CurrentThreadRandomDevice()() ); } );
}

void Dungeon::DevPanel::Data::makeTilesPage()
{
    addTitle( "Size" );
    addButton( "1 tile", "In front of the hero.", [this]() { brushSize = 1; }, brushSize == 1 );
    addButton( "3 x 3", "In front of the hero.", [this]() { brushSize = 3; }, brushSize == 3 );
    addButton( "Around", "8 tiles around the hero.", [this]() { brushSize = 0; }, brushSize == 0 );

    addTitle( "Tile" );
    for ( size_t i = 0; i < static_cast<size_t>( Brush::COUNT ); ++i ) {
        const Brush type = static_cast<Brush>( i );
        addButton(
            getBrushName( type ), "Puts it near the hero. Then click on the floor with the mouse to put more.",
            [this, type]() {
                brush = type;
                const Pos & hero = world().hero.pos;
                std::vector<Pos> tiles;
                for ( const Pos & direction : directions8 ) {
                    tiles.push_back( hero + direction );
                }
                if ( brushSize > 0 ) {
                    // The hero can look at a wall.
                    Pos direction = world().hero.facing;
                    for ( const Pos & other : directions4 ) {
                        direction = world().isOpaque( hero + direction ) ? other : direction;
                    }
                    const Pos center = hero + direction * ( brushSize / 2 + 1 );
                    tiles.assign( 1, center );
                    for ( size_t k = 0; k < directions8.size() && brushSize > 1; ++k ) {
                        tiles.push_back( center + directions8[k] );
                    }
                }
                change( [this, type, &tiles]( World & w ) {
                    bool isDone = false;
                    for ( const Pos & pos : tiles ) {
                        isDone = paint( w, pos, type ) || isDone;
                    }
                    if ( !isDone ) {
                        notice = "It is impossible here.";
                    }
                } );
            },
            brush == type );
    }
}

void Dungeon::DevPanel::Data::makeGalleryPage()
{
    if ( gallery == nullptr ) {
        gallery = std::make_unique<Gallery>();
        // The button "Next".
        selection() = 2;
    }

    Gallery & current = *gallery;
    const auto addPlay = [this]( const std::string & name, const std::string & text, const int32_t shift ) {
        addButton( name, text, [this, shift]() { gallery->play( gallery->getCurrent() + shift ); } );
    };

    addTitle( "Play" );
    addPlay( "Previous [,]", "The previous animation.", -1 );
    addPlay( "Next [.]", "The next animation.", 1 );
    addPlay( "Repeat [R]", "The same animation from the beginning.", 0 );
    addButton(
        "One after another", current.isAutomatic ? "The next animation starts on its own." : "The same animation is repeated.",
        [this]() { gallery->isAutomatic = !gallery->isAutomatic; }, current.isAutomatic );

    addTitle( "Groups" );
    for ( size_t i = 0; i < static_cast<size_t>( Gallery::Group::COUNT ); ++i ) {
        const Gallery::Group group = static_cast<Gallery::Group>( i );
        addButton(
            Gallery::getGroupName( group ), "Go to the first animation of this group.", [this, group]() { gallery->playGroup( group ); }, current.getGroup() == group );
    }

    const auto addLine = [this]( const std::string & text, const bool isOn ) {
        elements.emplace_back();
        elements.back().kind = Kind::TEXT;
        elements.back().name = text;
        elements.back().isOn = isOn;
    };
    addLine( std::to_string( current.getCurrent() + 1 ) + " / " + std::to_string( current.getCount() ) + "   " + Gallery::getGroupName( current.getGroup() ) + ": "
                 + current.getName(),
             true );
    addLine( current.getText(), false );
}

void Dungeon::DevPanel::Data::makeSelfTestPage()
{
    addTitle( "Rules" );
    if ( isSelfTestRunning ) {
        addButton( "Stop", "The game is slow while it is being tested.", [this]() {
            isSelfTestRunning = false;
            selfTest.reset();
        } );
    }
    else {
        addButton( "Start", "Floors, enemies, artifacts, abilities, saved runs and long games. It takes about 20 seconds.", [this]() {
            selfTest = std::make_unique<SelfTest>( 1000 );
            isSelfTestRunning = true;
        } );
        addButton( "Start with other numbers", "The same, but with other floors and other luck every time.", [this]() {
            selfTest = std::make_unique<SelfTest>( Rand::CurrentThreadRandomDevice()() );
            isSelfTestRunning = true;
        } );
    }

    const auto addLine = [this]( const std::string & text, const bool isOn ) {
        elements.emplace_back();
        elements.back().kind = Kind::TEXT;
        elements.back().name = text;
        elements.back().isOn = isOn;
    };

    if ( selfTest == nullptr ) {
        addLine( "The game checks its own rules. Your run is not touched.", false );
        addLine( "The same from the command line: fheroes2 --dungeon-self-test", false );
        return;
    }

    if ( isSelfTestRunning ) {
        addLine( "Testing: " + std::to_string( static_cast<int32_t>( selfTest->getProgress() * 100 ) ) + "%", true );
    }
    const std::vector<std::string> & report = selfTest->getReport();
    for ( size_t i = 0; i < report.size(); ++i ) {
        const bool isLast = !isSelfTestRunning && i + 1 == report.size();
        // Long lines are cut into several ones.
        for ( const std::string & line : splitText( report[i], FontType::normalWhite(), std::max( content.width, 300 ) ) ) {
            addLine( line, isLast );
        }
    }
}

void Dungeon::DevPanel::Data::makeClockPage()
{
    const bool isRealTime = getRecords().isRealTime;

    addTitle( "Clock" );
    const auto setRealTime = []( const bool isOn ) {
        getRecords().isRealTime = isOn;
        saveRecords();
    };
    addButton( "Real time", "Enemies have their own clock.", [setRealTime]() { setRealTime( true ); }, isRealTime );
    addButton( "Turns", "Enemies move after the hero.", [setRealTime]() { setRealTime( false ); }, !isRealTime );

    addTitle( "Speed" );
    static constexpr std::array<std::pair<double, const char *>, 5> speeds{ { { 0.1, "x0.1" }, { 0.25, "x0.25" }, { 0.5, "x0.5" }, { 1, "x1" }, { 2, "x2" } } };
    for ( const std::pair<double, const char *> & value : speeds ) {
        addButton(
            value.second, "Everything is slower or faster: the hero, enemies and the picture.",
            [this, newSpeed = value.first]() {
                run->makeTest();
                speed = newSpeed;
            },
            std::abs( speed - value.first ) < 0.001 );
    }

    addTitle( "Turn" );
    constexpr double shortest{ 200 };
    constexpr double longest{ 1500 };
    Widget & slider
        = addButton( turnDuration > 0 ? std::to_string( static_cast<int32_t>( turnDuration ) ) + " ms" : "usual",
                     "The time between two actions of an enemy in real time. Left and right keys change it. The usual one is 700 ms on the first floor.", {} );
    slider.kind = Kind::SLIDER;
    slider.value = ( ( turnDuration > 0 ? turnDuration : 745.0 - 45.0 * world().depth ) - shortest ) / ( longest - shortest );
    slider.step = 25 / ( longest - shortest );
    slider.onValue = [this]( const double value ) {
        run->makeTest();
        turnDuration = 25 * static_cast<int32_t>( ( shortest + value * ( longest - shortest ) ) / 25 + 0.5 );
    };
    addButton( "Usual", "Every floor has its own speed.", [this]() { turnDuration = 0; }, turnDuration <= 0 );

    addTitle( "Picture" );
    addButton( "Stopped", "Nothing moves behind the panel.", [this]() { isPictureStopped = !isPictureStopped; }, isPictureStopped );
    addButton( "1 frame [.]", "The game goes on for 1/60 of a second. The key is a dot.", [this]() { stepTime = 1000.0 / 60; } );
    addButton( "10 frames", "The game goes on for 1/6 of a second.", [this]() { stepTime = 10000.0 / 60; } );
    addButton( "1 turn [,]", "Every enemy does one action. The key is a comma.", [this]() {
        run->makeTest();
        for ( int32_t group = 0; group < clockGroupCount; ++group ) {
            run->act( { ActionType::CLOCK, {}, group } );
        }
        isChanged = true;
    } );

    addTitle( "Show" );
    addButton(
        "Information", "Time of a frame, the tile of the hero, the seed, enemies with their health and plans.", [this]() { isInfoShown = !isInfoShown; }, isInfoShown );
}

// ---------------------------------------------------------------- Layout and control

void Dungeon::DevPanel::Data::makeElements( const Image & canvas )
{
    isOld = false;
    canvasSize = { canvas.width(), canvas.height() };
    elements.clear();

    switch ( page ) {
    case Page::HERO:
        makeHeroPage();
        break;
    case Page::ARTIFACTS:
        makeArtifactsPage();
        break;
    case Page::MONSTERS:
        makeMonstersPage();
        break;
    case Page::DUNGEON:
        makeDungeonPage();
        break;
    case Page::TILES:
        makeTilesPage();
        break;
    case Page::GALLERY:
        makeGalleryPage();
        break;
    case Page::CLOCK:
        makeClockPage();
        break;
    case Page::SELF_TEST:
        makeSelfTestPage();
        break;
    default:
        assert( 0 );
        break;
    }

    constexpr int32_t margin{ 6 };
    constexpr int32_t tabHeight{ 24 };
    constexpr int32_t footerHeight{ 21 };
    const int32_t panelWidth = std::min( canvas.width() - 2 * margin, 1100 );
    const int32_t width = panelWidth - 24;

    int32_t x = 0;
    int32_t y = 0;
    const auto nextRow = [&x, &y]() {
        if ( x > 0 ) {
            x = 0;
            y += rowHeight + rowGap;
        }
    };

    for ( size_t i = 0; i < elements.size(); ++i ) {
        Widget & element = elements[i];

        if ( element.kind == Kind::TITLE ) {
            // Short groups can stay in the same line, all of them start at one of two positions.
            int32_t groupWidth = titleWidth;
            for ( size_t k = i + 1; k < elements.size() && ( elements[k].kind == Kind::BUTTON || elements[k].kind == Kind::SLIDER ); ++k ) {
                groupWidth += ( elements[k].kind == Kind::SLIDER ? 220 : getTextWidth( elements[k].name, FontType::normalWhite() ) + 16 ) + rowGap;
            }
            const int32_t half = width * 11 / 20;
            if ( x > 0 && x <= half && half + groupWidth <= width ) {
                x = half;
            }
            else {
                nextRow();
            }
            element.area = { x, y, titleWidth, rowHeight };
            x += titleWidth;
            continue;
        }

        if ( element.kind == Kind::ENTRY || element.kind == Kind::TEXT ) {
            nextRow();
            const int32_t columns = element.kind == Kind::ENTRY ? std::max( width / 360, 1 ) : 1;
            const int32_t entryWidth = ( width - ( columns - 1 ) * rowGap ) / columns;

            // Entries of the same row have the same height.
            const size_t end = std::min( i + static_cast<size_t>( columns ), elements.size() );
            int32_t height = element.kind == Kind::ENTRY ? pictureSize + 6 : 17;
            for ( size_t k = i; k < end && element.kind == Kind::ENTRY; ++k ) {
                const size_t lines = splitText( elements[k].text, FontType::smallWhite(), entryWidth - pictureSize - 18 ).size();
                height = std::max( height, 24 + static_cast<int32_t>( lines ) * 11 );
            }
            for ( size_t k = i; k < end; ++k ) {
                elements[k].area = { static_cast<int32_t>( k - i ) * ( entryWidth + rowGap ), y, entryWidth, height };
            }
            y += height + ( element.kind == Kind::ENTRY ? rowGap : 0 );
            i = end - 1;
            continue;
        }

        // Other buttons must not move while something is being typed.
        const int32_t elementWidth = element.kind == Kind::SLIDER ? 220 : ( element.isInput ? 140 : getTextWidth( element.name, FontType::normalWhite() ) + 16 );
        if ( x > titleWidth && x + elementWidth > width ) {
            nextRow();
            x = titleWidth;
        }
        element.area = { x, y, elementWidth, rowHeight };
        x += elementWidth + rowGap;
    }
    nextRow();
    contentHeight = y;

    // The hero is in the middle of the screen and must be visible, except for long lists.
    const bool isList = page == Page::ARTIFACTS || page == Page::MONSTERS;
    const int32_t maxHeight = isList ? canvas.height() - 90 : canvas.height() * 49 / 100;
    const int32_t height = std::min( tabHeight + 8 + contentHeight + footerHeight, maxHeight );
    panel = { ( canvas.width() - panelWidth ) / 2, canvas.height() - margin - height, panelWidth, height };
    content = { panel.x + 10, panel.y + tabHeight + 6, width, height - tabHeight - 8 - footerHeight };

    const int32_t tabWidth = std::min( 96, ( panelWidth - 90 ) / static_cast<int32_t>( pageCount ) );
    for ( size_t i = 0; i < pageCount; ++i ) {
        tabs[i] = { panel.x + 4 + static_cast<int32_t>( i ) * tabWidth, panel.y + 3, tabWidth - 3, tabHeight - 2 };
    }

    selection() = std::min( selection(), elements.size() - 1 );
    while ( selection() + 1 < elements.size() && !elements[selection()].isSelectable() ) {
        ++selection();
    }
    offset() = std::clamp( offset(), 0, std::max( contentHeight - content.height, 0 ) );
}

void Dungeon::DevPanel::Data::moveSelection( const Pos & direction )
{
    const Rect from = elements[selection()].area;
    size_t best = selection();
    int32_t bestScore = 0;

    for ( size_t i = 0; i < elements.size(); ++i ) {
        const Rect & area = elements[i].area;
        const int32_t dx = area.x + area.width / 2 - from.x - from.width / 2;
        const int32_t dy = area.y - from.y;
        if ( !elements[i].isSelectable() || i == selection() || dx * direction.x < 0 || dy * direction.y < 0 || ( direction.x != 0 && dy != 0 )
             || ( direction.y != 0 && dy == 0 ) ) {
            continue;
        }

        const int32_t score = std::abs( dy ) * 100 + std::abs( dx );
        if ( best == selection() || score < bestScore ) {
            best = i;
            bestScore = score;
        }
    }

    // The end of the line: the next line.
    for ( size_t i = selection(); best == selection() && direction.x != 0; ) {
        i += direction.x > 0 ? 1 : elements.size() - 1;
        if ( i >= elements.size() && direction.x > 0 ) {
            break;
        }
        i %= elements.size();
        if ( elements[i].isSelectable() ) {
            best = i;
        }
    }

    selection() = best;
    showSelection();
}

void Dungeon::DevPanel::Data::showSelection()
{
    const Rect & area = elements[selection()].area;
    offset() = std::min( offset(), area.y );
    offset() = std::max( offset(), area.y + area.height - content.height );
    // The titles above the first line must be visible as well.
    if ( area.y < content.height / 2 ) {
        offset() = 0;
    }
}

void Dungeon::DevPanel::Data::activate( const Widget & element )
{
    notice.clear();
    if ( element.action ) {
        // The list of elements can be changed by the action.
        const std::function<void()> action = element.action;
        action();
    }
    isOld = true;
}

void Dungeon::DevPanel::Data::setPage( const Page newPage )
{
    page = newPage;
    notice.clear();
    isOld = true;
}

// ---------------------------------------------------------------- Picture

void Dungeon::DevPanel::Data::drawElement( Image & image, const Widget & element, const bool isSelected ) const
{
    const Rect & area = element.area;
    const FontType font = isSelected || element.isOn ? FontType::normalYellow() : FontType::normalWhite();

    switch ( element.kind ) {
    case Kind::TITLE:
        drawText( image, element.name, FontType::normalYellow(), area.x, area.y + 4, area.width );
        return;
    case Kind::TEXT:
        drawText( image, element.name, element.isOn ? FontType::normalYellow() : FontType::normalWhite(), area.x, area.y, area.width );
        return;
    case Kind::BUTTON:
        drawStoneButton( image, area, isSelected, element.isOn );
        drawText( image, element.name, font, area.x + 8, area.y + 4, area.width - 10 );
        return;
    case Kind::SLIDER: {
        drawStoneButton( image, area, isSelected, false );
        const int32_t length = area.width - 90;
        const Rect line{ area.x + 80, area.y + area.height / 2 - 1, length, 3 };
        fill( image, line, colorBlack );
        const int32_t place = line.x + static_cast<int32_t>( std::clamp( element.value, 0.0, 1.0 ) * length );
        fill( image, { line.x, line.y, place - line.x, 3 }, colorGold );
        fill( image, { place - 3, area.y + 4, 7, area.height - 8 }, colorBlack );
        fill( image, { place - 2, area.y + 5, 5, area.height - 10 }, colorGoldBright );
        drawText( image, element.name, font, area.x + 8, area.y + 4, 70 );
        return;
    }
    case Kind::ENTRY: {
        drawStoneButton( image, area, isSelected, false );
        if ( element.isOn ) {
            fill( image, { area.x + 3, area.y + 3, 3, area.height - 6 }, page == Page::MONSTERS ? colorRed : colorGoldBright );
        }
        if ( element.picture != nullptr ) {
            fheroes2::Blit( *element.picture, image, area.x + 8 + ( pictureSize - element.picture->width() ) / 2,
                            area.y + ( area.height - element.picture->height() ) / 2 );
        }
        const int32_t x = area.x + pictureSize + 13;
        const int32_t textWidth = area.width - pictureSize - 18;
        drawText( image, element.name, font, x, area.y + 5, textWidth );
        int32_t y = area.y + 21;
        for ( const std::string & line : splitText( element.text, FontType::smallWhite(), textWidth ) ) {
            drawText( image, line, FontType::smallWhite(), x, y, textWidth );
            y += 11;
        }
        return;
    }
    default:
        break;
    }
}

void Dungeon::DevPanel::Data::drawInfo( Image & canvas )
{
    World & current = world();
    const int32_t scale = getCanvasScale();

    char numbers[160];
    std::vector<std::string> lines;
    snprintf( numbers, sizeof( numbers ), "%.0f fps, picture %.1f ms", 1000.0 / std::max( frameDuration, 0.1 ), drawDuration );
    lines.emplace_back( numbers );
    snprintf( numbers, sizeof( numbers ), "seed %u, floor %d, turn %d", run->getSetup().seed, current.depth, current.run.turns );
    lines.emplace_back( numbers );

    const Cell & cell = current.floor.at( current.hero.pos );
    snprintf( numbers, sizeof( numbers ), "hero %d:%d, %s, room %d, light %d", current.hero.pos.x, current.hero.pos.y, getTileName( cell.type ), cell.room,
              current.getLightRadius() );
    lines.emplace_back( numbers );
    snprintf( numbers, sizeof( numbers ), "enemies %d, bombs %d, ability %d, torch %d", static_cast<int32_t>( current.enemies.size() ),
              static_cast<int32_t>( current.bombs.size() ), current.abilityCooldown, current.torch );
    lines.emplace_back( numbers );

    // Creatures have their own lines right under them.
    for ( const Actor & actor : current.enemies ) {
        if ( !actor.isAlive() || !current.floor.at( actor.pos ).isVisible ) {
            continue;
        }

        const Point place = view->getTileCenter( actor.pos );
        std::array<std::string, 2> texts;
        snprintf( numbers, sizeof( numbers ), "id %d  %d/%d", actor.id, actor.hp, actor.maxHp );
        texts[0] = numbers;
        texts[1] = actor.isAwake ? getIntentName( actor.intent.type ) : "asleep";
        for ( size_t i = 0; i < actor.statuses.size(); ++i ) {
            if ( actor.statuses[i] > 0 ) {
                texts[1] += std::string( ", " ) + getStatusName( static_cast<Status>( i ) ) + ' ' + std::to_string( actor.statuses[i] );
            }
        }

        int32_t y = place.y / scale + 14;
        for ( const std::string & text : texts ) {
            const int32_t width = getTextWidth( text, FontType::smallWhite() );
            const int32_t x = place.x / scale - width / 2;
            darken( canvas, { x - 2, y - 1, width + 4, 11 }, 70 );
            drawText( canvas, text, actor.intent.type == IntentType::ATTACK ? FontType::smallYellow() : FontType::smallWhite(), x, y, width );
            y += 11;
        }
    }

    const Rect area{ 6, 82, 250, static_cast<int32_t>( lines.size() ) * 12 + 8 };
    drawPanel( canvas, area );
    for ( size_t i = 0; i < lines.size(); ++i ) {
        drawText( canvas, lines[i], FontType::smallWhite(), area.x + 6, area.y + 5 + static_cast<int32_t>( i ) * 12, area.width - 12 );
    }
}

// ---------------------------------------------------------------- Interface

Dungeon::DevPanel::DevPanel()
    : _data( std::make_unique<Data>() )
{
    // Do nothing.
}

Dungeon::DevPanel::~DevPanel() = default;

bool Dungeon::DevPanel::isOpeningKey( const fheroes2::Key key )
{
    return key == Key::KEY_F1 || key == Key::KEY_BACKQUOTE;
}

void Dungeon::DevPanel::attach( SavedRun & run, View & view )
{
    if ( !run.isTest() ) {
        // The run of the player must not have anything from the previous test.
        _data = std::make_unique<Data>();
    }

    _data->run = &run;
    _data->view = &view;
    _data->isOld = true;
    _data->isPictureStopped = false;
    run.getWorld().cheats = _data->cheats;
}

void Dungeon::DevPanel::open()
{
    _data->isOpen = true;
    _data->isOld = true;
    _data->notice.clear();
    _data->stepTime = 0;
    _data->loopTimer.reset();
}

bool Dungeon::DevPanel::isOpen() const
{
    return _data->isOpen;
}

bool Dungeon::DevPanel::isWorldChanged() const
{
    return _data->isChanged;
}

double Dungeon::DevPanel::getPictureTime() const
{
    return _data->pictureTime;
}

double Dungeon::DevPanel::getClockTime() const
{
    return _data->clockTime;
}

double Dungeon::DevPanel::getSpeed() const
{
    return _data->speed;
}

double Dungeon::DevPanel::getTurnDuration() const
{
    return _data->turnDuration;
}

std::optional<RunSetup> Dungeon::DevPanel::takeNextRun()
{
    return std::exchange( _data->nextRun, {} );
}

Dungeon::DevPanel::Result Dungeon::DevPanel::update()
{
    Data & data = *_data;
    LocalEvent & le = LocalEvent::Get();

    data.isChanged = false;
    if ( data.isOld || data.canvasSize != fheroes2::Size( getCanvas().width(), getCanvas().height() ) ) {
        data.makeElements( getCanvas() );
    }

    Key key = Key::NONE;
    bool isRepeated = false;
    bool isClicked = false;
    int32_t wheel = 0;

    // The frame rate is limited here.
    while ( true ) {
        if ( !le.HandleEvents( false, true ) ) {
            return Result::QUIT;
        }

        if ( le.isAnyKeyPressed() ) {
            key = le.getPressedKeyValue();
            isRepeated = le.isKeyPressRepeated();
        }
        isClicked = le.MouseClickLeft();
        wheel = le.isMouseWheelUp() ? -1 : ( le.isMouseWheelDown() ? 1 : 0 );

        if ( key != Key::NONE || isClicked || wheel != 0 || data.loopTimer.getMs() >= 8 ) {
            break;
        }
        fheroes2::delayforMs( 1 );
    }

    const double time = std::min( data.loopTimer.getS() * 1000, 100.0 );
    data.loopTimer.reset();

    const Point cursor = getCanvasCursor();
    const bool isMouseMoved = cursor != data.cursor;
    data.cursor = cursor;

    if ( ( isOpeningKey( key ) || key == Key::KEY_ESCAPE ) && !isRepeated ) {
        data.isOpen = false;
        return Result::CLOSED;
    }
    if ( key == Key::KEY_F4 && !isRepeated ) {
        toggleFullScreen();
        data.isOld = true;
    }

    // ---------------- Pages
    const size_t pageIndex = static_cast<size_t>( data.page );
    const bool isInput = data.elements[data.selection()].isInput;
    if ( key == Key::KEY_TAB || key == Key::KEY_E || key == Key::KEY_PAGE_DOWN ) {
        data.setPage( static_cast<Page>( ( pageIndex + 1 ) % pageCount ) );
    }
    else if ( key == Key::KEY_Q || key == Key::KEY_PAGE_UP ) {
        data.setPage( static_cast<Page>( ( pageIndex + pageCount - 1 ) % pageCount ) );
    }
    else if ( key >= Key::KEY_0 && key <= Key::KEY_9 ) {
        const size_t digit = static_cast<size_t>( key ) - static_cast<size_t>( Key::KEY_0 );
        if ( isInput ) {
            if ( data.seedText.size() < 10 ) {
                data.seedText += static_cast<char>( '0' + digit );
                data.notice.clear();
                data.isOld = true;
            }
        }
        else if ( digit >= 1 && digit <= pageCount ) {
            data.setPage( static_cast<Page>( digit - 1 ) );
        }
    }
    else if ( key == Key::KEY_BACKSPACE && isInput && !data.seedText.empty() ) {
        data.seedText.pop_back();
        data.isOld = true;
    }
    for ( size_t i = 0; i < pageCount; ++i ) {
        if ( isClicked && ( data.tabs[i] & cursor ) ) {
            data.setPage( static_cast<Page>( i ) );
        }
    }

    // ---------------- Elements
    const Widget * activated = nullptr;
    if ( !data.isOld ) {
        Widget & current = data.elements[data.selection()];
        const bool isSlider = current.kind == Kind::SLIDER;

        const auto changeSlider = [&data]( const Widget & slider, const double value ) {
            const std::function<void( double )> onValue = slider.onValue;
            onValue( std::clamp( value, 0.0, 1.0 ) );
            data.isOld = true;
        };

        if ( key == Key::KEY_UP || key == Key::KEY_W ) {
            data.moveSelection( { 0, -1 } );
        }
        else if ( key == Key::KEY_DOWN || key == Key::KEY_S ) {
            data.moveSelection( { 0, 1 } );
        }
        else if ( key == Key::KEY_LEFT || key == Key::KEY_A || key == Key::KEY_RIGHT || key == Key::KEY_D ) {
            const int32_t direction = key == Key::KEY_LEFT || key == Key::KEY_A ? -1 : 1;
            if ( isSlider ) {
                changeSlider( current, current.value + current.step * direction );
            }
            else {
                data.moveSelection( { direction, 0 } );
            }
        }
        else if ( ( key == Key::KEY_ENTER || key == Key::KEY_KP_ENTER || key == Key::KEY_SPACE ) && !isRepeated ) {
            activated = &current;
        }
        else if ( ( ( data.page == Page::CLOCK || data.page == Page::GALLERY ) && ( key == Key::KEY_PERIOD || key == Key::KEY_COMMA ) )
                  || ( data.page == Page::GALLERY && key == Key::KEY_R ) ) {
            const char symbol = key == Key::KEY_PERIOD ? '.' : ( key == Key::KEY_COMMA ? ',' : 'R' );
            for ( const Widget & element : data.elements ) {
                if ( element.name.find( std::string( "[" ) + symbol + ']' ) != std::string::npos ) {
                    activated = &element;
                }
            }
        }

        if ( wheel != 0 ) {
            data.offset() = std::clamp( data.offset() + wheel * 46, 0, std::max( data.contentHeight - data.content.height, 0 ) );
        }

        if ( data.content & cursor ) {
            const Point place{ cursor.x - data.content.x, cursor.y - data.content.y + data.offset() };
            for ( size_t i = 0; i < data.elements.size() && !data.isOld; ++i ) {
                const Widget & element = data.elements[i];
                if ( !element.isSelectable() || !( element.area & place ) ) {
                    continue;
                }
                if ( isMouseMoved || isClicked || wheel != 0 ) {
                    data.selection() = i;
                }
                if ( element.kind == Kind::SLIDER && ( isClicked || ( isMouseMoved && le.isMouseLeftButtonPressed() ) ) ) {
                    changeSlider( element, static_cast<double>( place.x - element.area.x - 80 ) / ( element.area.width - 90 ) );
                }
                else if ( isClicked ) {
                    activated = &element;
                }
            }
        }
        else if ( data.page == Page::TILES && !( data.panel & cursor ) && ( isClicked || ( isMouseMoved && le.isMouseLeftButtonPressed() ) ) ) {
            const Pos tile = data.view->getTileAt( le.getMouseCursorPos() );
            data.change( [&data, &tile]( World & world ) { paint( world, tile, data.brush ); } );
        }
    }

    if ( activated != nullptr ) {
        data.activate( *activated );
    }

    // ---------------- Time
    data.clockTime = data.stepTime;
    data.pictureTime = data.stepTime;
    if ( data.stepTime > 0 ) {
        data.run->makeTest();
        data.isPictureStopped = true;
        data.stepTime = 0;
    }
    else if ( !data.isPictureStopped ) {
        data.pictureTime = time * data.speed;
    }

    if ( data.page == Page::GALLERY && data.gallery != nullptr ) {
        data.isOld = data.gallery->update( time * data.speed ) || data.isOld;
    }
    data.stageTime = time * data.speed;

    if ( data.isSelfTestRunning ) {
        // The picture must not stand still for too long.
        const fheroes2::Time timer;
        while ( data.isSelfTestRunning && timer.getMs() < 30 ) {
            data.isSelfTestRunning = data.selfTest->step();
        }
        data.isOld = true;
    }

    if ( data.nextRun ) {
        return Result::NEXT_RUN;
    }
    if ( data.world().state != RunState::PLAYING ) {
        data.isOpen = false;
        return Result::CLOSED;
    }
    return Result::OPEN;
}

bool Dungeon::DevPanel::drawStage()
{
    Data & data = *_data;
    if ( data.page != Page::GALLERY || data.gallery == nullptr ) {
        return false;
    }

    startFrame();
    data.gallery->draw( data.stageTime );
    draw( getCanvas() );
    mergeCanvas();
    return true;
}

void Dungeon::DevPanel::startFrame()
{
    Data & data = *_data;
    // Numbers must not jump too fast to be read.
    const double duration = data.frameTimer.getS() * 1000;
    data.frameTimer.reset();
    data.frameDuration += ( std::min( duration, 1000.0 ) - data.frameDuration ) * 0.05;
    data.drawTimer.reset();
}

void Dungeon::DevPanel::draw( fheroes2::Image & canvas )
{
    Data & data = *_data;
    data.drawDuration += ( data.drawTimer.getS() * 1000 - data.drawDuration ) * 0.05;

    // There are other creatures in the gallery.
    if ( data.isInfoShown && !( data.isOpen && data.page == Page::GALLERY ) ) {
        data.drawInfo( canvas );
    }

    if ( data.run->isTest() ) {
        const std::string text = data.speed < 0.999 || data.speed > 1.001 ? "TEST RUN, x" + std::to_string( data.speed ).substr( 0, 4 ) : "TEST RUN";
        const int32_t width = getTextWidth( text, FontType::normalYellow() );
        const Rect area{ ( canvas.width() - width ) / 2 - 8, 4, width + 16, 21 };
        drawPanel( canvas, area );
        drawText( canvas, text, FontType::normalYellow(), area.x + 8, area.y + 3, width );
    }

    if ( !data.isOpen ) {
        return;
    }

    if ( data.isOld || data.canvasSize != fheroes2::Size( canvas.width(), canvas.height() ) ) {
        data.makeElements( canvas );
    }

    // Nothing should be readable behind it.
    darken( canvas, data.panel, 75 );
    drawPanel( canvas, data.panel );
    for ( size_t i = 0; i < pageCount; ++i ) {
        const Rect & tab = data.tabs[i];
        const bool isCurrent = i == static_cast<size_t>( data.page );
        const std::string name = getPageName( static_cast<Page>( i ) );
        drawStoneButton( canvas, tab, isCurrent || ( tab & data.cursor ), false );
        const int32_t width = std::min( getTextWidth( name, FontType::normalWhite() ), tab.width - 6 );
        drawText( canvas, name, isCurrent ? FontType::normalYellow() : FontType::normalWhite(), tab.x + ( tab.width - width ) / 2, tab.y + 4, tab.width - 6 );
    }
    drawText( canvas, "F1: close", FontType::smallWhite(), data.panel.x + data.panel.width - 58, data.panel.y + 9, 56 );

    // Elements are drawn on a separate image, because lists can be cut at any place.
    static Image page;
    page._disableTransformLayer();
    if ( page.width() != data.content.width || page.height() != data.content.height ) {
        page.resize( data.content.width, data.content.height );
    }
    fheroes2::Copy( canvas, data.content.x, data.content.y, page, 0, 0, data.content.width, data.content.height );
    for ( size_t i = 0; i < data.elements.size(); ++i ) {
        Widget element = data.elements[i];
        element.area.y -= data.offset();
        if ( element.area.y + element.area.height > 0 && element.area.y < page.height() ) {
            data.drawElement( page, element, i == data.selection() );
        }
    }
    fheroes2::Copy( page, 0, 0, canvas, data.content.x, data.content.y, page.width(), page.height() );

    const int32_t hidden = data.contentHeight - data.content.height;
    if ( hidden > 0 ) {
        const Rect bar{ data.panel.x + data.panel.width - 9, data.content.y, 4, data.content.height };
        const int32_t size = std::max( bar.height * data.content.height / data.contentHeight, 10 );
        fill( canvas, bar, colorBlack );
        fill( canvas, { bar.x, bar.y + ( bar.height - size ) * data.offset() / hidden, bar.width, size }, colorGold );
    }

    const int32_t footerY = data.panel.y + data.panel.height - 18;
    const std::string keys = "Q / E: page   arrows: choose   Enter: use";
    const int32_t keysWidth = getTextWidth( keys, FontType::smallWhite() );
    const Widget & selected = data.elements[data.selection()];
    const std::string text = !data.notice.empty() ? data.notice : ( selected.kind == Kind::ENTRY ? std::string() : selected.text );
    drawText( canvas, text, data.notice.empty() ? FontType::normalWhite() : FontType::normalYellow(), data.panel.x + 10, footerY, data.panel.width - keysWidth - 36 );
    drawText( canvas, keys, FontType::smallWhite(), data.panel.x + data.panel.width - keysWidth - 12, footerY + 2, keysWidth );
}
