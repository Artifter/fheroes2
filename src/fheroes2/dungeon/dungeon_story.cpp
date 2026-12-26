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

#include "dungeon_story.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "artifact.h"
#include "audio.h"
#include "audio_manager.h"
#include "cursor.h"
#include "dungeon_canvas.h"
#include "dungeon_enemies.h"
#include "dungeon_heroes.h"
#include "dungeon_items.h"
#include "dungeon_map.h"
#include "dungeon_records.h"
#include "dungeon_story_pictures.h"
#include "dungeon_view.h"
#include "game_assets.h"
#include "icn.h"
#include "image.h"
#include "localevent.h"
#include "m82.h"
#include "monster.h"
#include "mus.h"
#include "rand.h"
#include "timing.h"
#include "tools.h"
#include "translations.h"
#include "ui_text.h"

namespace
{
    using namespace Dungeon;

    using fheroes2::FontColor;
    using fheroes2::FontSize;
    using fheroes2::FontType;
    using fheroes2::Image;
    using fheroes2::Point;
    using fheroes2::Rect;

    // ---------------------------------------------------------------- What has been told

    bool isTold( const std::string & id )
    {
        const std::vector<std::string> & story = getRecords().story;
        return std::find( story.begin(), story.end(), id ) != story.end();
    }

    void setTold( const std::string & id )
    {
        if ( !isTold( id ) ) {
            getRecords().story.push_back( id );
            saveRecords();
        }
    }

    constexpr const char * openingId{ "opening" };
    constexpr const char * endingId{ "ending" };
    constexpr const char * chairId{ "chair" };

    std::string getFloorId( const int32_t depth )
    {
        return "floor " + std::to_string( depth );
    }

    // ---------------------------------------------------------------- Pages

    struct Page
    {
        Scene scene{ Scene::HOLE };
        const char * text{ "" };
    };

    const std::vector<Page> & getOpening()
    {
        static const std::vector<Page> pages{
            { Scene::HOLE, gettext_noop( "My goat fell into a hole behind the castle, so I went to look. There was no goat. There were stairs, and light." ) },
            { Scene::FLOORS, gettext_noop( "Below the stairs lies a dungeon, one floor under another. Every floor is full of artifacts. And of things with teeth." ) },
            { Scene::SPELL,
              gettext_noop(
                  "On the top step lay a scroll with a spell. It puts a golden ring under a soldier and a torch above. From then on, the soldier does what I think." ) },
            { Scene::STUDY,
              gettext_noop( "So I stay upstairs with my soup, and my servants go down. If one dies, I still know what it has seen. And I have many servants." ) } };
        return pages;
    }

    // One for every floor.
    const std::array<Page, floorCount> & getDiscoveries()
    {
        static const std::array<Page, floorCount> pages{
            { { Scene::BURNT_RINGS,
                gettext_noop(
                    "The dead on the first floor stand on burnt circles. I know that shape. Somebody used my spell here before me, and never came back for his soldiers." ) },
              { Scene::GRAVES,
                gettext_noop( "The graves on the second floor belong to warlocks. I counted eleven. The twelfth is open and swept clean, and it is about my length." ) },
              { Scene::GOBLINS,
                gettext_noop(
                    "I watched the goblins. At night they carry artifacts up from below, put them on their stands and dust them. Nobody hides a treasure like that. I put out cheese for rats like that." ) },
              { Scene::LIST,
                gettext_noop( "The foreman of the mine keeps a list. Not of servants. Of warlocks. The last line is about me, and the ink is older than I am." ) },
              { Scene::FURNACE,
                gettext_noop(
                    "The furnaces make the artifacts. They also make golden rings: small ones for wolves, wide ones for ogres. One is still warm. It would fit a man in a robe." ) },
              { Scene::DOOR,
                gettext_noop( "Behind the last beast there is a small door. Candle light comes out from under it, and a smell of soup. It is my soup." ) } } };
        return pages;
    }

    const std::vector<Page> & getEnding()
    {
        static const std::vector<Page>
            pages{ { Scene::OPEN_DOOR,
                     gettext_noop( "The beast is dead, and my servant opened the small door. No treasure. A table, a candle, a bowl of soup and a crystal ball." ) },
                   { Scene::SAME_STUDY,
                     gettext_noop( "In the ball there was a room in a tower, and a man in purple who was staring into a crystal ball. I raised my hand. So did he." ) },
                   { Scene::LAST_RING, gettext_noop( "Then I looked down. There is a golden ring under my feet. I do not know how long it has been there." ) },
                   { Scene::FACE, gettext_noop( "And I remembered something. I have never owned a goat." ) },
                   { Scene::FACE_WITH_RING, gettext_noop( "So. Whoever you are up there: you have used up %{count} of my servants. Please be more careful with me." ) } };
        return pages;
    }

    const Page & getChairPage()
    {
        static const Page page{
            Scene::CHAIR,
            gettext_noop(
                "The same door, the same table. But this time somebody had pulled out the chair for me, and the soup was hot. I did not sit down. Was that you?" ) };
        return page;
    }

    // ---------------------------------------------------------------- Drawing

    // The same colors as in menus.
    constexpr uint8_t colorBlack{ 36 };
    constexpr uint8_t colorGold{ 117 };
    constexpr uint8_t colorGoldDark{ 124 };

    constexpr double pageFadeTime{ 260 };
    // Letters per millisecond.
    constexpr double typingSpeed{ 0.075 };

    std::vector<std::string> splitText( const std::string & text, const FontType font, const int32_t maxWidth )
    {
        std::vector<std::string> lines;
        std::string line;

        for ( const std::string & word : StringSplit( text, ' ' ) ) {
            const std::string longer = line.empty() ? word : line + ' ' + word;
            if ( line.empty() || fheroes2::Text( longer, font ).width() <= maxWidth ) {
                line = longer;
                continue;
            }
            lines.push_back( std::move( line ) );
            line = word;
        }

        if ( !line.empty() ) {
            lines.push_back( std::move( line ) );
        }
        return lines;
    }

    // Lines of almost the same length look better than a long line and a single word.
    std::vector<std::string> splitTextEvenly( const std::string & text, const FontType font, const int32_t maxWidth )
    {
        std::vector<std::string> result = splitText( text, font, maxWidth );
        for ( int32_t width = maxWidth - 12; width > 60 && result.size() > 1; width -= 12 ) {
            std::vector<std::string> lines = splitText( text, font, width );
            if ( lines.size() > result.size() ) {
                break;
            }
            result = std::move( lines );
        }
        return result;
    }

    // A dark transparent stone with a thin golden frame, like all other elements. Only changed pixels are shown above the floor, so black ones have to be a bit
    // different.
    void drawBox( Image & image, const Rect & area )
    {
        const Rect roi = Rect{ 0, 0, image.width(), image.height() } ^ area;
        fheroes2::ApplyAlpha( image, roi.x, roi.y, image, roi.x, roi.y, roi.width, roi.height, 52 );
        fheroes2::DrawRect( image, area, colorBlack );
        fheroes2::DrawRect( image, { area.x + 1, area.y + 1, area.width - 2, area.height - 2 }, colorGoldDark );
    }

    std::string replaceText( std::string text, const char * pattern, const std::string & value )
    {
        StringReplace( text, pattern, value );
        return text;
    }

    struct SceneSound
    {
        Scene scene{ Scene::HOLE };
        double time{ 0 };
        int sound{ 0 };
    };

    // The warlock hears the same sound when he puts his spell on soldiers and when he sees the ring under himself.
    constexpr std::array<SceneSound, 5> sceneSounds{ { { Scene::SPELL, 1300, M82::HYPNOTIZ },
                                                       { Scene::OPEN_DOOR, 200, M82::DRAWBRG },
                                                       { Scene::LAST_RING, 1500, M82::HYPNOTIZ },
                                                       { Scene::GRAVES, 500, M82::GHSTMOVE },
                                                       { Scene::FURNACE, 300, M82::FELMMOVE } } };

    // Any key goes on, Escape skips everything. Returns false if the application is going to be closed.
    bool showPages( const std::vector<Page> & pages, const int32_t servantId, const int32_t beastId )
    {
        Cursor::Get().SetThemes( Cursor::POINTER );

        LocalEvent & le = LocalEvent::Get();
        le.reset();

        StoryPainter painter( servantId, beastId );
        const FontType font = FontType::normalWhite();
        constexpr int32_t lineHeight{ 18 };

        size_t index = 0;
        double time = 0;
        double typed = 0;
        // More than zero if the picture is going away.
        double endingTime = 0;

        fheroes2::Time timer;
        while ( index < pages.size() ) {
            bool isNext = false;
            while ( true ) {
                if ( !le.HandleEvents( false, true ) ) {
                    return false;
                }
                if ( le.isAnyKeyPressed() && !le.isKeyPressRepeated() ) {
                    const fheroes2::Key key = le.getPressedKeyValue();
                    if ( key == fheroes2::Key::KEY_F4 ) {
                        toggleFullScreen();
                    }
                    else if ( key == fheroes2::Key::KEY_ESCAPE ) {
                        return true;
                    }
                    else {
                        isNext = true;
                    }
                }
                isNext = isNext || le.MouseClickLeft();
                if ( isNext || timer.getMs() >= 14 ) {
                    break;
                }
                fheroes2::delayforMs( 1 );
            }

            const double deltaTime = std::min( timer.getS() * 1000, 100.0 );
            timer.reset();

            const Page & page = pages[index];
            const std::string text = replaceText( _( page.text ), "%{count}", std::to_string( getServantCount() ) );

            const double oldTime = time;
            time += deltaTime;
            typed += deltaTime * typingSpeed;
            if ( endingTime > 0 ) {
                endingTime += deltaTime;
            }
            // The player was probably pressing keys during the fight.
            if ( isNext && time > 350 && endingTime <= 0 ) {
                if ( typed < static_cast<double>( text.size() ) ) {
                    typed = static_cast<double>( text.size() );
                }
                else {
                    endingTime = 1;
                }
            }
            if ( endingTime > pageFadeTime ) {
                ++index;
                time = 0;
                typed = 0;
                endingTime = 0;
                continue;
            }

            for ( const SceneSound & sound : sceneSounds ) {
                if ( sound.scene == page.scene && oldTime < sound.time && time >= sound.time ) {
                    AudioManager::PlaySound( sound.sound );
                }
            }

            // The canvas could have been changed.
            Image & canvas = getCanvas();
            const int32_t width = canvas.width();
            const int32_t height = canvas.height();
            const int32_t textWidth = std::min( width - 40, 620 );
            constexpr int32_t bandHeight{ lineHeight * 3 + 32 };

            Frame & frame = getFrame();
            std::fill( frame.pixels.begin(), frame.pixels.end(), 0xFF000000U );
            const Rect area{ 0, 0, frame.width, std::max( frame.height - bandHeight * getCanvasScale(), 1 ) };
            const double brightness = std::min( time / pageFadeTime, 1.0 ) * ( 1 - endingTime / pageFadeTime );
            painter.draw( page.scene, frame, area, time, deltaTime, brightness );

            grabScreen();
            if ( endingTime <= 0 ) {
                const std::vector<std::string> lines = splitTextEvenly( text, font, textWidth );
                const int32_t top = height - bandHeight + 7 + ( 3 - static_cast<int32_t>( std::min<size_t>( lines.size(), 3 ) ) ) * lineHeight / 2;
                size_t lettersLeft = static_cast<size_t>( std::max( typed, 0.0 ) );
                for ( size_t i = 0; i < lines.size() && lettersLeft > 0; ++i ) {
                    const int32_t x = ( width - fheroes2::Text( lines[i], font ).width() ) / 2;
                    fheroes2::Text( lines[i].substr( 0, lettersLeft ), font ).draw( x, top + static_cast<int32_t>( i ) * lineHeight, canvas );
                    lettersLeft -= std::min( lettersLeft, lines[i].size() );
                }

                if ( typed >= static_cast<double>( text.size() ) ) {
                    const bool isLast = index + 1 == pages.size();
                    const fheroes2::Text hint( isLast ? _( "Any key: go on" ) : _( "Any key: next     Esc: skip" ), FontType::smallYellow() );
                    hint.draw( ( width - hint.width() ) / 2, height - 16, canvas );
                }
            }
            mergeCanvas();
        }

        return true;
    }

    // The last boss that the warlock has seen.
    int32_t lastBeastId{ Monster::BLACK_DRAGON };

    int32_t getBestFloor()
    {
        int32_t result = 0;
        for ( const HeroRecord & record : getRecords().heroes ) {
            result = std::max( result, record.bestFloor );
        }
        return result;
    }

    // Pages about floors go one after another even if several floors were reached at once.
    std::vector<Page> takeDiscoveries( const size_t maxCount )
    {
        std::vector<Page> pages;
        const int32_t bestFloor = std::min( getBestFloor(), floorCount );
        for ( int32_t depth = 1; depth <= bestFloor && pages.size() < maxCount; ++depth ) {
            if ( !isTold( getFloorId( depth ) ) ) {
                pages.push_back( getDiscoveries()[static_cast<size_t>( depth - 1 )] );
                setTold( getFloorId( depth ) );
            }
        }
        return pages;
    }

    void playStoryMusic()
    {
        AudioManager::PlayMusicAsync( MUS::WARLOCK_CASTLE, Music::PlaybackMode::RESUME_AND_PLAY_INFINITE );
    }
}

bool Dungeon::showOpening()
{
    if ( isTold( openingId ) ) {
        return true;
    }

    setTold( openingId );
    playStoryMusic();
    return showPages( getOpening(), Monster::PIKEMAN, Monster::BLACK_DRAGON );
}

bool Dungeon::showEnding( const World & world )
{
    // Nothing of the previous story may be missing.
    std::vector<Page> pages = takeDiscoveries( floorCount );

    if ( !isTold( endingId ) ) {
        setTold( endingId );
        pages.insert( pages.end(), getEnding().begin(), getEnding().end() );
    }
    else if ( !isTold( chairId ) ) {
        setTold( chairId );
        pages.push_back( getChairPage() );
    }

    if ( pages.empty() ) {
        return true;
    }

    playStoryMusic();
    return showPages( pages, world.hero.monsterId, lastBeastId );
}

bool Dungeon::showDiscoveries( const World & world )
{
    const std::vector<Page> pages = takeDiscoveries( 1 );
    if ( pages.empty() ) {
        return true;
    }

    playStoryMusic();
    return showPages( pages, world.hero.monsterId, lastBeastId );
}

bool Dungeon::showJournal()
{
    struct Entry
    {
        std::string id;
        const char * name;
        const char * lock;
        std::vector<Page> pages;
    };

    std::vector<Entry> entries;
    static const std::array<const char *, floorCount> names{ gettext_noop( "Burnt circles" ), gettext_noop( "Twelve graves" ),      gettext_noop( "Honest goblins" ),
                                                             gettext_noop( "The list" ),      gettext_noop( "Rings of all sizes" ), gettext_noop( "The small door" ) };
    entries.push_back( { openingId, _( "The goat" ), "", getOpening() } );
    for ( int32_t depth = 1; depth <= floorCount; ++depth ) {
        const size_t index = static_cast<size_t>( depth - 1 );
        entries.push_back( { getFloorId( depth ), _( names[index] ), _( "Reach floor %{floor}" ), { getDiscoveries()[index] } } );
    }
    entries.push_back( { endingId, _( "The room below" ), _( "Reach the bottom" ), getEnding() } );
    entries.push_back( { chairId, _( "The chair" ), _( "Reach the bottom again" ), { getChairPage() } } );

    const int32_t count = static_cast<int32_t>( entries.size() );
    constexpr int32_t rowHeight{ 25 };
    int32_t selected = 0;

    LocalEvent & le = LocalEvent::Get();
    le.reset();
    StoryPainter painter( Monster::PIKEMAN, Monster::BLACK_DRAGON );
    fheroes2::Time timer;
    double time = 0;
    Point oldCursor = getCanvasCursor();

    while ( true ) {
        if ( !le.HandleEvents( true, true ) ) {
            return false;
        }

        Image & canvas = getCanvas();
        const int32_t width = canvas.width();
        const int32_t height = canvas.height();
        const Rect panel{ width / 2 - 170, std::max( ( height - count * rowHeight - 76 ) / 2, 4 ), 340, count * rowHeight + 76 };
        const auto getRow = [&panel]( const int32_t index ) { return Rect{ panel.x + 12, panel.y + 42 + index * rowHeight, panel.width - 24, rowHeight - 3 }; };

        const Point cursor = getCanvasCursor();
        int32_t chosen = -1;
        for ( int32_t i = 0; i < count; ++i ) {
            if ( cursor != oldCursor && ( getRow( i ) & cursor ) ) {
                selected = i;
            }
            if ( le.MouseClickLeft() && ( getRow( i ) & cursor ) ) {
                selected = i;
                chosen = i;
            }
        }
        oldCursor = cursor;

        if ( le.isAnyKeyPressed() ) {
            switch ( le.getPressedKeyValue() ) {
            case fheroes2::Key::KEY_ESCAPE:
            case fheroes2::Key::KEY_J:
                return true;
            case fheroes2::Key::KEY_UP:
            case fheroes2::Key::KEY_W:
                selected = ( selected + count - 1 ) % count;
                break;
            case fheroes2::Key::KEY_DOWN:
            case fheroes2::Key::KEY_S:
                selected = ( selected + 1 ) % count;
                break;
            case fheroes2::Key::KEY_ENTER:
            case fheroes2::Key::KEY_KP_ENTER:
            case fheroes2::Key::KEY_SPACE:
                chosen = selected;
                break;
            case fheroes2::Key::KEY_F4:
                toggleFullScreen();
                continue;
            default:
                break;
            }
        }

        if ( chosen >= 0 ) {
            const Entry & entry = entries[static_cast<size_t>( chosen )];
            if ( isTold( entry.id ) ) {
                if ( !showPages( entry.pages, Monster::PIKEMAN, Monster::BLACK_DRAGON ) ) {
                    return false;
                }
                le.reset();
                timer.reset();
                continue;
            }
            AudioManager::PlaySound( M82::BADLUCK );
        }

        const double deltaTime = std::min( timer.getS() * 1000, 100.0 );
        timer.reset();
        time += deltaTime;

        Frame & frame = getFrame();
        painter.draw( Scene::STUDY, frame, { 0, 0, frame.width, frame.height }, time, deltaTime, 0.35 );
        grabScreen();

        drawBox( canvas, panel );
        const fheroes2::Text title( _( "What I know" ), { FontSize::LARGE, FontColor::GOLDEN_GRADIENT } );
        title.draw( panel.x + ( panel.width - title.width() ) / 2, panel.y + 7, canvas );

        for ( int32_t i = 0; i < count; ++i ) {
            const Entry & entry = entries[static_cast<size_t>( i )];
            const Rect row = getRow( i );
            const bool isKnown = isTold( entry.id );
            if ( i == selected ) {
                fheroes2::DrawRect( canvas, row, isKnown ? colorGold : colorGoldDark );
            }
            const FontType font = isKnown ? ( i == selected ? FontType::normalYellow() : FontType::normalWhite() ) : FontType{ FontSize::NORMAL, FontColor::GRAY };
            fheroes2::Text( isKnown ? entry.name : "???", font ).draw( row.x + 10, row.y + 4, canvas );
            if ( !isKnown ) {
                const fheroes2::Text lock( replaceText( entry.lock, "%{floor}", std::to_string( i ) ), FontType::smallWhite() );
                lock.draw( row.x + row.width - lock.width() - 10, row.y + 7, canvas );
            }
        }

        const fheroes2::Text hint( _( "Enter: read     Esc: back" ), FontType::smallWhite() );
        hint.draw( panel.x + ( panel.width - hint.width() ) / 2, panel.y + panel.height - 21, canvas );
        mergeCanvas();
    }
}

// ---------------------------------------------------------------- Texts for menus

int32_t Dungeon::getServantCount()
{
    int32_t result = 0;
    for ( const HeroRecord & record : getRecords().heroes ) {
        result += record.runs;
    }
    return result;
}

const fheroes2::Image & Dungeon::getWarlockPortrait()
{
    return Assets::getImage( ICN::PORTMEDI, 36 );
}

std::string Dungeon::getServantRemark( const HeroType type )
{
    switch ( type ) {
    case HeroType::PIKEMAN:
        return _( "Brave, strong and easy to replace." );
    case HeroType::WOLF:
        return _( "Eats what it kills. That saves me the lunch." );
    case HeroType::ELF:
        return _( "Keeps away from danger. We have that in common." );
    case HeroType::VAMPIRE:
        return _( "Already dead, so nothing can go wrong." );
    case HeroType::ROGUE:
        return _( "Has stolen my spoons. Now steals for me." );
    case HeroType::MAGE:
        return _( "My assistant. Asked for more money." );
    default:
        break;
    }
    return {};
}

namespace
{
    // What the warlock says when his servant was killed by this creature.
    const char * getKillerRemark( const int32_t monsterId )
    {
        switch ( monsterId ) {
        case Monster::SKELETON:
            return gettext_noop( "A skeleton did that? It does not even have arms. It has arm bones." );
        case Monster::ZOMBIE:
            return gettext_noop( "Zombies are slower than my grandmother. There was time to write me a letter." );
        case Monster::MUTANT_ZOMBIE:
            return gettext_noop( "I could smell that one from up here." );
        case Monster::GHOST:
            return gettext_noop( "It only moves when you look away. So you looked away." );
        case Monster::VAMPIRE:
            return gettext_noop( "The vampire sends its compliments to the cook." );
        case Monster::MUMMY:
            return gettext_noop( "Killed with a bandage. That is new." );
        case Monster::LICH:
            return gettext_noop( "It is a cloud. You walk out of a cloud." );
        case Monster::DWARF:
            return gettext_noop( "The shield is in FRONT of the dwarf. I did mention that." );
        case Monster::DRUID:
            return gettext_noop( "Always kill the one who does the shouting first." );
        case Monster::GOBLIN:
            return gettext_noop( "A goblin. If anybody asks, it was a dragon." );
        case Monster::ROGUE:
            return gettext_noop( "Robbed and stabbed. In that order, I hope. No, wait. It was my gold." );
        case Monster::ORC:
            return gettext_noop( "Orcs shoot in straight lines. Guess who stood in one." );
        case Monster::WOLF:
            return gettext_noop( "The wolf comes back along the same line. They always do." );
        case Monster::BOAR:
            return gettext_noop( "It runs straight ahead. One step to the side. ONE." );
        case Monster::OGRE:
            return gettext_noop( "A club that big takes a moment to fall. The moment was wasted." );
        case Monster::TROLL:
            return gettext_noop( "Hit by a rock. The rock was not even looking." );
        case Monster::UNICORN:
            return gettext_noop( "A unicorn. In the songs they never mention what the horn is for." );
        case Monster::CENTAUR:
            return gettext_noop( "Half a horse, and still twice as clever." );
        case Monster::NOMAD:
            return gettext_noop( "Run over by a horse. Underground." );
        case Monster::HALFLING:
            return gettext_noop( "Half a man with a whole bomb. I should hire that one." );
        case Monster::ROC:
            return gettext_noop( "Killed by a chicken. A big one, but a chicken." );
        case Monster::SPRITE:
            return gettext_noop( "It is as big as my hand. I could have killed it with a slipper." );
        case Monster::GARGOYLE:
            return gettext_noop( "A statue with wings and an open mouth. What was unclear about that?" );
        case Monster::EARTH_ELEMENT:
            return gettext_noop( "Killed by dirt. With arms." );
        case Monster::FIRE_ELEMENT:
            return gettext_noop( "It was made of fire. That was the hint." );
        case Monster::AIR_ELEMENT:
            return gettext_noop( "Killed by the weather, six floors under the ground." );
        case Monster::WATER_ELEMENT:
            return gettext_noop( "Drowned while standing up. It takes talent." );
        case Monster::MINOTAUR:
            return gettext_noop( "It gets dizzy when it spins. You only have to live that long." );
        case Monster::MEDUSA:
            return gettext_noop( "Do not look at her, I said. Now I have another garden statue." );
        case Monster::GENIE:
            return gettext_noop( "Three wishes, and it was not even one of ours." );
        case Monster::IRON_GOLEM:
            return gettext_noop( "It copies every step. It learned that badly from somebody." );
        case Monster::PHOENIX:
            return gettext_noop( "You killed it. Then you turned your back on the ashes. Twice?" );
        case Monster::BONE_DRAGON:
            return gettext_noop( "A dragon without skin, lungs or a heart. It won anyway." );
        case Monster::POWER_LICH:
            return gettext_noop( "He keeps my servant now. As a servant. I am insulted." );
        case Monster::CYCLOPS:
            return gettext_noop( "It had one eye and still saw it coming. We had two." );
        case Monster::HYDRA:
            return gettext_noop( "It had enough heads for everybody. We only had the one." );
        case Monster::TITAN:
            return gettext_noop( "So close. He only had to stand up once." );
        case Monster::BLACK_DRAGON:
            return gettext_noop( "Eaten by the last dragon. At least it was a good restaurant." );
        default:
            break;
        }
        return nullptr;
    }

    const char * choose( const std::vector<const char *> & texts, const int32_t seed )
    {
        return texts[static_cast<size_t>( std::abs( seed ) ) % texts.size()];
    }
}

std::string Dungeon::getRunRemark( const World & world )
{
    // This text is not a part of the game, so it must not touch the generator of the world.
    const int32_t seed = world.run.turns * 7 + world.run.kills * 3 + world.run.damageDealt + world.depth;
    const int32_t itemCount = static_cast<int32_t>( world.items.size() );

    std::string text;
    if ( world.state == RunState::VICTORY ) {
        text = _( choose( { gettext_noop( "That was the bottom. I wanted to stop now. I notice that I am already looking at the next servant." ),
                            gettext_noop( "Everything is mine: %{count} artifacts and one servant who came back. I did not expect the servant." ),
                            gettext_noop( "We have won. I feel a hand on my shoulder. There is nobody. Shall we go again?" ),
                            gettext_noop( "The good shelf is full. I shall buy a second shelf. Send somebody." ) },
                          seed ) );
    }
    else {
        const std::vector<EnemyInfo> & enemies = getEnemies();
        const auto killer = std::find_if( enemies.begin(), enemies.end(), [&world]( const EnemyInfo & enemy ) { return world.run.killer == _( enemy.name ); } );
        const char * remark = killer != enemies.end() ? getKillerRemark( killer->monsterId ) : nullptr;

        if ( remark != nullptr ) {
            text = _( remark );
        }
        else if ( world.run.killer == _( "fire" ) ) {
            text = _( choose( { gettext_noop( "Burnt. I smelled it upstairs. For a moment I was hungry." ),
                                gettext_noop( "Fire goes out if you wait. Servants too, it seems." ) },
                              seed ) );
        }
        else if ( world.run.killer == _( "poison" ) ) {
            text = _( choose( { gettext_noop( "Poison is slow. There was time to look for a heart. There was no looking." ),
                                gettext_noop( "Green cloud, green face, no servant." ) },
                              seed ) );
        }
        else {
            text = _( choose( { gettext_noop( "Killed by the floor. Not by somebody ON the floor. By the floor." ),
                                gettext_noop( "Nobody did it. That is the embarrassing part." ) },
                              seed ) );
        }

        text += ' ';
        if ( world.depth == 1 && seed % 2 == 0 ) {
            text += _( "On the first floor! I had not even sat down." );
        }
        else if ( itemCount == 0 ) {
            text += _( "And not one artifact." );
        }
        else if ( itemCount >= 8 ) {
            text += _( "And %{count} artifacts are still lying down there. I shall not sleep." );
        }
        else {
            text += _(
                choose( { gettext_noop( "The next one is already on the stairs." ), gettext_noop( "Next!" ),
                          gettext_noop( "The ring is free again. Who wants it? Nobody? You, then." ), gettext_noop( "The spell still works. Only the servant does not." ),
                          gettext_noop( "I will send somebody to look. That is how this started." ), gettext_noop( "Another one, please." ) },
                        seed / 5 ) );
        }
    }

    return replaceText( text, "%{count}", std::to_string( itemCount ) );
}

// ---------------------------------------------------------------- Voice

namespace
{
    enum class Moment : uint8_t
    {
        START,
        // For every creature, in the order of HeroType.
        START_PIKEMAN,
        START_WOLF,
        START_ELF,
        START_VAMPIRE,
        START_ROGUE,
        START_MAGE,
        CONTINUED,

        CRYPT,
        WARRENS,
        FURNACE,
        // The floor has never been reached before.
        NEW_FLOOR_2,
        NEW_FLOOR_3,
        NEW_FLOOR_4,
        NEW_FLOOR_5,
        NEW_FLOOR_6,
        LAST_FLOOR,
        DARKNESS,
        FLOOD,
        INVASION,
        GOLD_RUSH,
        FALL,

        BONE_DRAGON,
        LICH_LORD,
        CYCLOPS,
        HYDRA,
        TITAN,
        BLACK_DRAGON,
        BOSS_KILLED,

        ARTIFACT,
        LEGENDARY,
        CURSED_ARTIFACT,
        PHOENIX,
        STORM_LORD,
        FROST_KING,
        LICH,
        MIDAS,
        DRAGON,

        WEAK,
        WEAK_WITH_POTION,
        SPIKES,
        FIRE,
        TORCH_IS_OUT,
        COMBO,
        SECRET,
        LOCKED_IN,
        ROOM_CLEARED,
        RICH,
        BOUGHT,

        TREASURE,
        SHOP,
        ALTAR,
        GAMBLING,
        CURSE,
        PRISON,
        DUEL,
        CRUMBLING,
        LIBRARY,
        FORGE,

        IDLE,
        // After the ending he knows that somebody steers him as well.
        IDLE_KNOWING,
        START_KNOWING
    };

    // Lines are not longer than about 60 letters, otherwise nobody has time to read them.
    const std::vector<const char *> & getLines( const Moment moment )
    {
        static const std::map<Moment, std::vector<const char *>> lines{
            { Moment::START,
              { gettext_noop( "Rule one: if it glitters, it is mine." ), gettext_noop( "Bring everything. Bring yourself too, if there is room." ),
                gettext_noop( "Number %{number}. I do not learn names anymore." ), gettext_noop( "The last one was very sorry. Do better." ),
                gettext_noop( "If you must die, die somewhere easy to reach." ), gettext_noop( "There is soup when you come back. Nobody has had any yet." ),
                gettext_noop( "Have you seen a goat down there? No? Go on, then." ) } },
            { Moment::START_PIKEMAN,
              { gettext_noop( "Long stick, short life. Go." ), gettext_noop( "The sharp end goes into them. That was the training." ),
                gettext_noop( "The pike is borrowed. Bring back the pike." ) } },
            { Moment::START_WOLF,
              { gettext_noop( "Good dog. Fetch." ), gettext_noop( "Do not bury the skeletons. They are out for a reason." ),
                gettext_noop( "If it squeaks, bite it. If it glitters, bring it." ) } },
            { Moment::START_ELF,
              { gettext_noop( "Three hundred years of archery. Now earn your keep." ), gettext_noop( "Shoot first. They will not ask questions either." ),
                gettext_noop( "Keep your distance. From them, not from the gold." ) } },
            { Moment::START_VAMPIRE,
              { gettext_noop( "You cannot die twice. Please do not prove me wrong." ), gettext_noop( "No windows down there. You will love it." ),
                gettext_noop( "Drink as much as you like. Not the green ones." ) } },
            { Moment::START_ROGUE,
              { gettext_noop( "Steal everything. For once it is allowed." ), gettext_noop( "I have counted my spoons. I will count them again." ),
                gettext_noop( "Go where the light is not. Come back with what shines." ) } },
            { Moment::START_MAGE,
              { gettext_noop( "Nine years of study, for this. I know the feeling." ), gettext_noop( "Do not set fire to anything I could sell." ),
                gettext_noop( "About your pay: let us talk when you are back." ) } },
            { Moment::CONTINUED,
              { gettext_noop( "There you are. I have not moved you. Much." ), gettext_noop( "Where were we? Ah. In trouble." ),
                gettext_noop( "Good, still alive. I had to eat something." ) } },

            { Moment::CRYPT,
              { gettext_noop( "Everybody here is dead. Try to be different." ), gettext_noop( "Who still lights these torches? I am not paying for it." ),
                gettext_noop( "If a grave is open, somebody is out." ), gettext_noop( "It is quiet. That never lasts." ) } },
            { Moment::WARRENS,
              { gettext_noop( "Goblins. Mind your pockets. They are MY pockets." ), gettext_noop( "It smells of wet dog. And of dry goblin." ),
                gettext_noop( "Somebody digs here day and night. Not for gold." ), gettext_noop( "They are awake, and they have clubs." ) } },
            { Moment::FURNACE,
              { gettext_noop( "It is hot. Do not melt, I need the armour." ), gettext_noop( "If your boots burn, run. It does not help, but run." ),
                gettext_noop( "Who pays for all this firewood?" ), gettext_noop( "Warm at last. My soup would like it here." ) } },
            { Moment::NEW_FLOOR_2, { gettext_noop( "Graves with names on them. I know some of these names." ) } },
            { Moment::NEW_FLOOR_3, { gettext_noop( "Look how clean the artifacts are. Who dusts down here?" ) } },
            { Moment::NEW_FLOOR_4, { gettext_noop( "There is a desk. Why do ogres need a desk?" ) } },
            { Moment::NEW_FLOOR_5, { gettext_noop( "Somebody is hammering. Something small. Something round." ) } },
            { Moment::NEW_FLOOR_6, { gettext_noop( "Candle light? Down here? And I smell soup." ) } },
            { Moment::LAST_FLOOR,
              { gettext_noop( "The last floor. We both know what is behind the door." ), gettext_noop( "Everything down here is bigger. The artifacts too, I hope." ),
                gettext_noop( "No more stairs after this. Make it count." ) } },
            { Moment::DARKNESS, { gettext_noop( "Who turned off the light? And can I hire him?" ), gettext_noop( "Dark. Good for thieves. We are thieves. Good." ) } },
            { Moment::FLOOD, { gettext_noop( "Water. Can you swim? I never asked." ), gettext_noop( "Whoever lives above them forgot the bath." ) } },
            { Moment::INVASION,
              { gettext_noop( "Those do not live on this floor. Neither do you. Hurry." ), gettext_noop( "Visitors. How rude. We were here first." ) } },
            { Moment::GOLD_RUSH, { gettext_noop( "Gold! It is melting! Forget the monsters! RUN!" ), gettext_noop( "Take it all! Use your hat! Use THEIR hats!" ) } },
            { Moment::FALL,
              { gettext_noop( "That was the short way." ), gettext_noop( "Stairs. We had STAIRS." ), gettext_noop( "Did you jump, or did I?" ),
                gettext_noop( "Faster than walking. Louder, too." ) } },

            { Moment::BONE_DRAGON, { gettext_noop( "That was a dragon once. Nobody has told it." ), gettext_noop( "So many bones. My dog would cry with joy." ) } },
            { Moment::LICH_LORD, { gettext_noop( "A colleague. Kill him." ), gettext_noop( "He has servants too. Break them first." ) } },
            { Moment::CYCLOPS, { gettext_noop( "One eye. Stand where it is not looking." ), gettext_noop( "Do not stare. It wins every time." ) } },
            { Moment::HYDRA,
              { gettext_noop( "Count the heads. Now count yours. Be careful." ), gettext_noop( "Every head wants a piece. There is not enough of you." ) } },
            { Moment::TITAN, { gettext_noop( "He is as tall as my tower. Aim for the ankles." ), gettext_noop( "Do not stand in the water. You will see why." ) } },
            { Moment::BLACK_DRAGON, { gettext_noop( "When it breathes in, be somewhere else." ), gettext_noop( "Such a coat! I mean: such a dragon." ) } },
            { Moment::BOSS_KILLED,
              { gettext_noop( "Now look in its pockets." ), gettext_noop( "And THAT is why I keep you." ), gettext_noop( "Dead? Kick it. Good. Dead." ),
                gettext_noop( "You are growing. Do not ask for a bigger bed." ) } },

            { Moment::ARTIFACT,
              { gettext_noop( "Mine." ), gettext_noop( "Oh, that is pretty. Careful. CAREFUL." ), gettext_noop( "That one goes on the good shelf." ),
                gettext_noop( "Somebody has put it there on purpose. Never mind." ), gettext_noop( "Take it. Do not lick it." ),
                gettext_noop( "My neighbour has one like that. Had." ), gettext_noop( "Just one more. I can stop whenever I like." ),
                gettext_noop( "It hums. Is it supposed to hum?" ), gettext_noop( "Wear it, use it, but do not scratch it." ),
                gettext_noop( "Not a speck of dust on it. Strange." ), gettext_noop( "I did not know that I needed this. I do." ) } },
            { Moment::LEGENDARY,
              { gettext_noop( "Do you know what that costs? Do not run with it!" ), gettext_noop( "I would trade you for that. I would trade ten of you." ),
                gettext_noop( "Hold it higher. Let me see. Oh. OH." ) } },
            { Moment::CURSED_ARTIFACT,
              { gettext_noop( "Cursed? You are the one who holds it, not me." ), gettext_noop( "It was free. Do not complain about the curse." ) } },
            { Moment::PHOENIX, { gettext_noop( "You are on fire. Leave it, it suits you." ) } },
            { Moment::STORM_LORD, { gettext_noop( "My hair stands up. From HERE." ) } },
            { Moment::FROST_KING, { gettext_noop( "A king now? You still carry my bags." ) } },
            { Moment::LICH, { gettext_noop( "I sent down a servant and got a colleague." ) } },
            { Moment::MIDAS, { gettext_noop( "Do not touch my things! No, wait. Touch ALL my things!" ) } },
            { Moment::DRAGON, { gettext_noop( "That is a dragon. I am sure I sent down a %{name}." ) } },

            { Moment::WEAK,
              { gettext_noop( "Not now! You are carrying my things!" ), gettext_noop( "You are leaking." ), gettext_noop( "Run. That was not a suggestion." ),
                gettext_noop( "Look for a heart. Any heart. I do not judge." ), gettext_noop( "I am only looking at the next one. Just looking." ),
                gettext_noop( "If you fall, fall on something cheap." ) } },
            { Moment::WEAK_WITH_POTION,
              { gettext_noop( "Drink the mercury! What are you saving it for?" ), gettext_noop( "Key 1. The bottle. NOW." ),
                gettext_noop( "You have a bottle! It is not a decoration!" ) } },
            { Moment::SPIKES,
              { gettext_noop( "Those were spikes. I saw them from up here." ), gettext_noop( "The floor with holes in it? Not for feet." ),
                gettext_noop( "Up, down, up, down. You go when it is DOWN." ) } },
            { Moment::FIRE,
              { gettext_noop( "Fire is hot. Write that down." ), gettext_noop( "Stop burning. You are my property." ), gettext_noop( "Around the fire. AROUND." ) } },
            { Moment::TORCH_IS_OUT, { gettext_noop( "The torch is out! Take fire from the wall!" ), gettext_noop( "I cannot see a thing. They can." ) } },
            { Moment::COMBO,
              { gettext_noop( "Slower! I cannot count the gold!" ), gettext_noop( "Who taught you that? I did. I will say I did." ),
                gettext_noop( "Is that still one servant? It sounds like ten." ), gettext_noop( "Yes! Again! I nearly dropped my soup!" ),
                gettext_noop( "Leave one alive, to tell the others." ) } },
            { Moment::SECRET,
              { gettext_noop( "A room that is on no map. My favourite kind." ), gettext_noop( "Who hides a room? Somebody with something in it." ),
                gettext_noop( "I knew it. I did not, but that is what I will say." ) } },
            { Moment::LOCKED_IN,
              { gettext_noop( "Locked in. The poor things. With you, I mean." ), gettext_noop( "The doors are shut. So nobody can steal my reward." ),
                gettext_noop( "It is a trap. It is also a treasure. Fight." ) } },
            { Moment::ROOM_CLEARED,
              { gettext_noop( "Quiet. I like it quiet. Where is the reward?" ), gettext_noop( "Good. Tidy up later. Or never." ),
                gettext_noop( "And now turn over every stone." ) } },
            { Moment::RICH,
              { gettext_noop( "%{gold} gold. Say it again, but slowly." ), gettext_noop( "Can you still walk with all that gold? Try." ),
                gettext_noop( "Do not spend it on yourself." ) } },
            { Moment::BOUGHT,
              { gettext_noop( "You PAID for it?" ), gettext_noop( "Did you at least haggle?" ), gettext_noop( "With money. Mine. I need to sit down." ) } },

            { Moment::TREASURE, { gettext_noop( "Only one? Then take the heaviest." ), gettext_noop( "Choose well. I shall cry about the others." ) } },
            { Moment::SHOP,
              { gettext_noop( "A shop, down here. Who buys? Well. We do." ), gettext_noop( "Ask if he takes buttons." ),
                gettext_noop( "Prices. The most horrible thing in this dungeon." ) } },
            { Moment::ALTAR,
              { gettext_noop( "A bit of blood for a lot of power. It is not MY blood." ), gettext_noop( "Pay with your health. You have so much of it." ) } },
            { Moment::GAMBLING, { gettext_noop( "Do not gamble with my gold! ...What did we win?" ), gettext_noop( "It eats gold. We have a lot in common." ) } },
            { Moment::CURSE, { gettext_noop( "A cursed chest. I have considered it. Open it." ), gettext_noop( "Everybody will come for you. For you. Not for me." ) } },
            { Moment::PRISON, { gettext_noop( "Two prisoners. Take the one that eats less." ), gettext_noop( "Free help! My favourite price." ) } },
            { Moment::DUEL, { gettext_noop( "A statue that guards something. Let us rob it." ), gettext_noop( "It is only stone. So far." ) } },
            { Moment::CRUMBLING,
              { gettext_noop( "The floor breaks. Walk as if you owe it money." ), gettext_noop( "Think first. Then step. Not the other way around." ) } },
            { Moment::LIBRARY, { gettext_noop( "Books! Read one. Read it out loud, slowly." ), gettext_noop( "Only one scroll? I hate libraries." ) } },
            { Moment::FORGE, { gettext_noop( "Two bad ones in, one good one out. Thrifty." ), gettext_noop( "Melt what you hate. Not the pretty ones." ) } },

            { Moment::IDLE,
              { gettext_noop( "The dungeon will not rob itself." ), gettext_noop( "Are you asleep, or am I?" ),
                gettext_noop( "I have statues. They are cheaper than you." ), gettext_noop( "Take your time. I will only live three hundred years." ),
                gettext_noop( "My soup is getting cold. Move." ), gettext_noop( "If you have found a chair, it is mine." ), gettext_noop( "Hm? No, I was awake." ) } },
            { Moment::IDLE_KNOWING,
              { gettext_noop( "Hello? You, up there? Shall we go on?" ), gettext_noop( "I cannot move when you do not. I have tried." ),
                gettext_noop( "Is it late where you are? It is always late here." ), gettext_noop( "We are both sitting and staring at a ball. Admit it." ) } },
            { Moment::START_KNOWING,
              { gettext_noop( "I wanted to go to bed. This was YOUR idea." ), gettext_noop( "You choose, I point, he dies. It is a good system." ),
                gettext_noop( "Another one? You are worse than me." ) } },
        };

        return lines.at( moment );
    }

    // Some artifacts deserve their own words. Returns nullptr for all others.
    const char * getArtifactLine( const int32_t artifactId )
    {
        switch ( artifactId ) {
        case Artifact::GOLDEN_GOOSE:
            return gettext_noop( "A goose that lays artifacts. Better than any goat." );
        case Artifact::ANKH:
            return gettext_noop( "Now you can die twice. How practical." );
        case Artifact::RABBIT_FOOT:
            return gettext_noop( "A lucky foot. Not so lucky for the rabbit." );
        case Artifact::TAX_LIEN:
            return gettext_noop( "Taxes. Even down there." );
        case Artifact::HIDEOUS_MASK:
            return gettext_noop( "Put it on. Yes. Much better." );
        case Artifact::ENDLESS_SACK_GOLD:
            return gettext_noop( "Endless, they say. I will count it." );
        case Artifact::EVIL_EYE:
            return gettext_noop( "It looks at me. Turn it around." );
        case Artifact::GOLDEN_HORSESHOE:
            return gettext_noop( "Where is the rest of the horse?" );
        case Artifact::BOOK_ELEMENTS:
            return gettext_noop( "A book! There are pictures too, for you." );
        case Artifact::WIZARD_HAT:
            return gettext_noop( "That is my hat size. How do they know my hat size?" );
        case Artifact::GOLD_WATCH:
            return gettext_noop( "It is dinner time. It is always dinner time." );
        case Artifact::TELESCOPE:
            return gettext_noop( "Do NOT point it upstairs." );
        case Artifact::MAGE_RING:
            return gettext_noop( "A golden ring. Not that kind. I hope." );
        case Artifact::ENDLESS_CORD_WOOD:
            return gettext_noop( "Firewood. I send a hero and get firewood." );
        case Artifact::PENDANT_FREE_WILL:
            return gettext_noop( "Free will? You? Give me that when you are back." );
        case Artifact::ULTIMATE_CROWN:
            return gettext_noop( "The crown is for me. You are only wearing it in." );
        case Artifact::GAMBLER_LUCKY_COIN:
            return gettext_noop( "Heads I win, tails you lose." );
        case Artifact::STATESMAN_QUILL:
            return gettext_noop( "A quill that turns gold into blood. Politics." );
        default:
            break;
        }
        return nullptr;
    }

    constexpr double slideTime{ 220 };

    // How important a line is. Less important ones need a longer silence before them.
    enum class Weight : uint8_t
    {
        CHAT,
        USUAL,
        IMPORTANT,
        URGENT
    };

    // Lines that have already been said are not repeated until all others of the same kind are said. It is also true for the next runs.
    std::string getNextLine( const Moment moment )
    {
        static std::map<Moment, std::vector<size_t>> left;
        static std::map<Moment, size_t> last;

        const std::vector<const char *> & lines = getLines( moment );
        std::vector<size_t> & rest = left[moment];
        if ( rest.empty() ) {
            const auto previous = last.find( moment );
            for ( size_t i = 0; i < lines.size(); ++i ) {
                if ( lines.size() == 1 || previous == last.end() || previous->second != i ) {
                    rest.push_back( i );
                }
            }
        }

        const size_t index = Rand::Get( static_cast<uint32_t>( rest.size() - 1 ) );
        const size_t line = rest[index];
        rest.erase( rest.begin() + static_cast<ptrdiff_t>( index ) );
        last[moment] = line;
        return _( lines[line] );
    }
}

struct Narrator::Data
{
    explicit Data( const World & world_ )
        : world( world_ )
    {
        // Do nothing.
    }

    const World & world;

    std::string text;
    double textTime{ 0 };
    double textDuration{ 0 };
    Weight textWeight{ Weight::CHAT };

    // It waits until he is allowed to speak again.
    std::string nextText;
    Weight nextWeight{ Weight::CHAT };
    double nextTime{ 0 };

    // Time since the last line.
    double silence{ 100000 };

    Pos heroPos;
    double idleTime{ 0 };
    double idleLimit{ 22000 };
    bool isWeak{ false };
    double weakTime{ 0 };
    int32_t richLimit{ 200 };
    int32_t lastRoom{ -1 };
    uint32_t seenRooms{ 0 };
    int32_t bestFloor{ 0 };
    int32_t comboLimit{ 8 };

    void say( std::string line, const Weight weight )
    {
        if ( line.empty() || getRecords().isWarlockSilent || ( !nextText.empty() && weight < nextWeight ) ) {
            return;
        }

        line = replaceText( std::move( line ), "%{name}", _( getHero( world.heroType ).name ) );
        line = replaceText( std::move( line ), "%{gold}", std::to_string( world.gold ) );
        // Runs are counted when they end.
        nextText = replaceText( std::move( line ), "%{number}", std::to_string( getServantCount() + 1 ) );
        nextWeight = weight;
        nextTime = 0;
    }

    void say( const Moment moment, const Weight weight )
    {
        // He does not waste a line that nobody is going to hear.
        if ( !getRecords().isWarlockSilent && ( nextText.empty() || weight >= nextWeight ) && ( weight >= Weight::IMPORTANT || silence > 9000 ) ) {
            say( getNextLine( moment ), weight );
        }
    }

    // Effects and texts have their own dice, the ones of the world must not be touched.
    static bool isLucky( const uint32_t percent )
    {
        return Rand::Get( 1, 100 ) <= percent;
    }

    bool isDanger() const
    {
        return std::any_of( world.enemies.begin(), world.enemies.end(), [this]( const Actor & enemy ) {
            return enemy.isAlive() && enemy.isAwake && World::isHostile( enemy ) && world.floor.at( enemy.pos ).isVisible;
        } );
    }

    void greet()
    {
        if ( world.run.turns > 0 ) {
            say( Moment::CONTINUED, Weight::IMPORTANT );
        }
        else if ( isTold( endingId ) && isLucky( 25 ) ) {
            say( Moment::START_KNOWING, Weight::IMPORTANT );
        }
        else if ( isLucky( 45 ) ) {
            say( Moment::START, Weight::IMPORTANT );
        }
        else {
            say( static_cast<Moment>( static_cast<int32_t>( Moment::START_PIKEMAN ) + static_cast<int32_t>( world.heroType ) ), Weight::IMPORTANT );
        }
    }

    void enterFloor( const bool isFalling )
    {
        seenRooms = 0;
        lastRoom = -1;
        idleTime = 0;

        const int32_t depth = world.depth;
        const bool isNewFloor = depth > bestFloor;
        bestFloor = std::max( bestFloor, depth );

        if ( isNewFloor && depth >= 2 && depth <= floorCount ) {
            say( static_cast<Moment>( static_cast<int32_t>( Moment::NEW_FLOOR_2 ) + depth - 2 ), Weight::IMPORTANT );
            return;
        }
        if ( isFalling && isLucky( 80 ) ) {
            say( Moment::FALL, Weight::IMPORTANT );
            return;
        }

        switch ( world.floor.event ) {
        case FloorEvent::DARKNESS:
            say( Moment::DARKNESS, Weight::IMPORTANT );
            return;
        case FloorEvent::FLOOD:
            say( Moment::FLOOD, Weight::IMPORTANT );
            return;
        case FloorEvent::INVASION:
            say( Moment::INVASION, Weight::IMPORTANT );
            return;
        case FloorEvent::GOLD_RUSH:
            say( Moment::GOLD_RUSH, Weight::IMPORTANT );
            return;
        default:
            break;
        }

        if ( depth == floorCount ) {
            say( Moment::LAST_FLOOR, Weight::IMPORTANT );
        }
        else if ( world.floor.theme == Theme::CRYPT ) {
            say( Moment::CRYPT, Weight::USUAL );
        }
        else {
            say( world.floor.theme == Theme::WARRENS ? Moment::WARRENS : Moment::FURNACE, Weight::USUAL );
        }
    }

    void meetBoss( const int32_t monsterId )
    {
        lastBeastId = world.depth == floorCount ? monsterId : lastBeastId;

        switch ( monsterId ) {
        case Monster::BONE_DRAGON:
            say( Moment::BONE_DRAGON, Weight::URGENT );
            break;
        case Monster::POWER_LICH:
            say( Moment::LICH_LORD, Weight::URGENT );
            break;
        case Monster::CYCLOPS:
            say( Moment::CYCLOPS, Weight::URGENT );
            break;
        case Monster::HYDRA:
            say( Moment::HYDRA, Weight::URGENT );
            break;
        case Monster::TITAN:
            say( Moment::TITAN, Weight::URGENT );
            break;
        case Monster::BLACK_DRAGON:
            say( Moment::BLACK_DRAGON, Weight::URGENT );
            break;
        default:
            break;
        }
    }

    void takeArtifact( const ItemInfo & item )
    {
        if ( item.isTransformation ) {
            static const std::map<Family, Moment> moments{ { Family::FIRE, Moment::PHOENIX }, { Family::STORM, Moment::STORM_LORD }, { Family::ICE, Moment::FROST_KING },
                                                           { Family::DEATH, Moment::LICH },   { Family::GOLD, Moment::MIDAS },       { Family::DRAGON, Moment::DRAGON } };
            const auto moment = moments.find( item.family );
            if ( moment != moments.end() ) {
                say( moment->second, Weight::URGENT );
            }
            return;
        }

        const char * line = getArtifactLine( item.artifactId );
        if ( line != nullptr && isLucky( 75 ) ) {
            say( _( line ), Weight::USUAL );
        }
        else if ( item.artifactId == Artifact::BLACK_PEARL || item.artifactId == Artifact::FIZBIN_MISFORTUNE ) {
            say( Moment::CURSED_ARTIFACT, Weight::USUAL );
        }
        else if ( item.rarity == Rarity::LEGENDARY ) {
            say( Moment::LEGENDARY, Weight::USUAL );
        }
        else if ( isLucky( 55 ) ) {
            say( Moment::ARTIFACT, Weight::USUAL );
        }
    }

    void enterRoom( const Room & room )
    {
        const uint32_t bit = 1U << static_cast<uint32_t>( room.type );
        if ( ( seenRooms & bit ) != 0 ) {
            return;
        }
        seenRooms |= bit;

        switch ( room.type ) {
        case RoomType::TREASURE:
            say( Moment::TREASURE, Weight::USUAL );
            break;
        case RoomType::SHOP:
            say( Moment::SHOP, Weight::USUAL );
            break;
        case RoomType::ALTAR:
            say( Moment::ALTAR, Weight::USUAL );
            break;
        case RoomType::SECRET:
            say( Moment::SECRET, Weight::IMPORTANT );
            break;
        case RoomType::GAMBLING:
            say( Moment::GAMBLING, Weight::IMPORTANT );
            break;
        case RoomType::CURSE:
            say( Moment::CURSE, Weight::IMPORTANT );
            break;
        case RoomType::PRISON:
            say( Moment::PRISON, Weight::IMPORTANT );
            break;
        case RoomType::DUEL:
            say( Moment::DUEL, Weight::IMPORTANT );
            break;
        case RoomType::CRUMBLING:
            say( Moment::CRUMBLING, Weight::IMPORTANT );
            break;
        case RoomType::LIBRARY:
            say( Moment::LIBRARY, Weight::IMPORTANT );
            break;
        case RoomType::FORGE:
            say( Moment::FORGE, Weight::IMPORTANT );
            break;
        default:
            break;
        }
    }

    // Watches everything that has no events.
    void watch( const double deltaTime )
    {
        const Actor & hero = world.hero;
        if ( world.state != RunState::PLAYING ) {
            nextText.clear();
            return;
        }

        weakTime = std::max( weakTime - deltaTime, 0.0 );
        const bool isWeakNow = hero.hp <= 2 || hero.hp * 5 <= world.stats.maxHp;
        if ( isWeakNow && !isWeak && weakTime <= 0 ) {
            weakTime = 45000;
            const bool hasPotion = world.consumables[static_cast<size_t>( Consumable::MERCURY )] > 0;
            say( hasPotion ? Moment::WEAK_WITH_POTION : Moment::WEAK, Weight::URGENT );
        }
        isWeak = isWeakNow;

        // It was quiet for a long time.
        if ( text.empty() && nextText.empty() && silence > 45000 && idleTime < 2000 && !isDanger() ) {
            say( world.floor.theme == Theme::CRYPT ? Moment::CRYPT : ( world.floor.theme == Theme::WARRENS ? Moment::WARRENS : Moment::FURNACE ), Weight::CHAT );
        }

        if ( world.gold >= richLimit ) {
            richLimit = world.gold / 200 * 200 + 200;
            say( Moment::RICH, Weight::CHAT );
        }

        const int32_t room = world.floor.at( hero.pos ).room;
        if ( room != lastRoom ) {
            lastRoom = room;
            if ( room >= 0 && static_cast<size_t>( room ) < world.floor.rooms.size() ) {
                enterRoom( world.floor.rooms[static_cast<size_t>( room )] );
            }
        }

        if ( hero.pos != heroPos ) {
            heroPos = hero.pos;
            idleTime = 0;
            idleLimit = 22000;
        }
        else {
            idleTime += deltaTime;
        }
        if ( idleTime > idleLimit && !isDanger() ) {
            idleTime = 0;
            // He loses interest.
            idleLimit *= 2;
            say( isTold( endingId ) && isLucky( 50 ) ? Moment::IDLE_KNOWING : Moment::IDLE, Weight::IMPORTANT );
        }
    }
};

Narrator::Narrator( const World & world )
    : _data( std::make_unique<Data>( world ) )
{
    _data->heroPos = world.hero.pos;
    _data->bestFloor = std::max( getBestFloor(), world.depth );
    _data->richLimit = std::max( world.gold / 200 * 200 + 200, 200 );
    if ( world.floor.at( world.hero.pos ).room >= 0 ) {
        _data->lastRoom = world.floor.at( world.hero.pos ).room;
    }
    _data->greet();
}

Narrator::~Narrator() = default;

void Narrator::addEvents( const std::vector<Event> & events )
{
    Data & data = *_data;
    const World & world = data.world;

    const bool isNewFloor = world.run.turns > 0 && std::any_of( events.begin(), events.end(), []( const Event & event ) { return event.type == EventType::NEW_FLOOR; } );
    const bool isHurt
        = std::any_of( events.begin(), events.end(), []( const Event & event ) { return event.type == EventType::HIT && event.actorId == heroId && event.value > 0; } );
    if ( isNewFloor && world.depth > 1 ) {
        // Only those who fall are hurt by a new floor.
        data.enterFloor( isHurt );
    }
    else if ( isHurt && !data.isDanger() ) {
        const Cell & cell = world.floor.at( world.hero.pos );
        if ( cell.type == TileType::SPIKES ) {
            data.say( Moment::SPIKES, Weight::USUAL );
        }
        else if ( cell.fire > 0 || world.hero.has( Status::BURNING ) ) {
            data.say( Moment::FIRE, Weight::USUAL );
        }
    }

    for ( const Event & event : events ) {
        switch ( event.type ) {
        case EventType::BOSS_APPEARED:
            data.meetBoss( event.monsterId );
            break;
        case EventType::DEATH:
            if ( event.flag && event.actorId != heroId ) {
                data.say( Moment::BOSS_KILLED, Weight::URGENT );
            }
            break;
        case EventType::PICKUP:
            if ( event.itemId > 0 ) {
                data.takeArtifact( getItem( event.itemId ) );
            }
            break;
        case EventType::COMBO:
            if ( event.value < data.comboLimit ) {
                data.comboLimit = event.value < 8 ? 8 : data.comboLimit;
            }
            else {
                data.comboLimit = event.value + 8;
                data.say( Moment::COMBO, Weight::IMPORTANT );
            }
            break;
        case EventType::TORCH:
            if ( !event.flag ) {
                data.say( Moment::TORCH_IS_OUT, Weight::IMPORTANT );
            }
            break;
        case EventType::DOORS:
            if ( event.flag && event.tiles.size() > 0 && Data::isLucky( 50 ) ) {
                data.say( Moment::LOCKED_IN, Weight::USUAL );
            }
            break;
        case EventType::ROOM_CLEARED:
            if ( Data::isLucky( 35 ) ) {
                data.say( Moment::ROOM_CLEARED, Weight::USUAL );
            }
            break;
        default:
            break;
        }
    }
}

void Narrator::draw( fheroes2::Image & canvas, const Rect & area, const double deltaTime, const bool isBusy )
{
    Data & data = *_data;
    data.watch( deltaTime );

    if ( getRecords().isWarlockSilent ) {
        data.text.clear();
        data.nextText.clear();
        return;
    }

    if ( !data.text.empty() ) {
        data.textTime += deltaTime;
        if ( data.textTime > data.textDuration ) {
            data.text.clear();
            data.silence = 0;
        }
    }
    else {
        data.silence += deltaTime;
    }

    if ( !data.nextText.empty() ) {
        // Nobody needs an answer to something that happened long ago.
        constexpr double maxDelay{ 6500 };
        static constexpr std::array<double, 4> pauses{ 26000, 15000, 5000, 1500 };

        data.nextTime += deltaTime;
        const bool canInterrupt = data.nextWeight == Weight::URGENT && data.textWeight != Weight::URGENT && data.textTime > 1000;
        const bool isPossible = data.text.empty() ? data.silence > pauses[static_cast<size_t>( data.nextWeight )] : canInterrupt;
        if ( isPossible && !isBusy ) {
            data.text = std::move( data.nextText );
            data.nextText.clear();
            data.textWeight = data.nextWeight;
            data.textTime = 0;
            data.textDuration = 1900 + 52.0 * static_cast<double>( data.text.size() );
        }
        else if ( data.nextTime > maxDelay ) {
            data.nextText.clear();
        }
    }

    if ( data.text.empty() ) {
        return;
    }

    const Image & portrait = getWarlockPortrait();
    const FontType font = canvas.width() >= 1000 && canvas.height() >= 700 ? FontType::normalWhite() : FontType::smallWhite();
    const int32_t lineHeight = font.size == FontSize::SMALL ? 12 : 17;
    const int32_t maxTextWidth = std::min( area.width - portrait.width() - 22, font.size == FontSize::SMALL ? 190 : 270 );
    if ( maxTextWidth < 90 ) {
        return;
    }

    const std::vector<std::string> lines = splitTextEvenly( data.text, font, maxTextWidth );
    int32_t textWidth = 0;
    for ( const std::string & line : lines ) {
        textWidth = std::max( textWidth, fheroes2::Text( line, font ).width() );
    }

    const int32_t textHeight = static_cast<int32_t>( lines.size() ) * lineHeight;
    const Rect size{ 0, 0, portrait.width() + textWidth + 20, std::max( portrait.height() + 4, textHeight + 8 ) };
    const int32_t x = std::clamp( ( canvas.width() - size.width ) / 2, area.x, std::max( area.x + area.width - size.width, area.x ) );

    // It slides in from the upper edge and goes back.
    const double openness = std::min( { data.textTime / slideTime, ( data.textDuration - data.textTime ) / slideTime, 1.0 } );
    const int32_t y = area.y - static_cast<int32_t>( std::lround( ( 1 - std::max( openness, 0.0 ) ) * ( size.height + area.y ) ) );

    drawBox( canvas, { x, y, size.width, size.height } );
    fheroes2::Blit( portrait, canvas, x + 2, y + 2 );
    for ( size_t i = 0; i < lines.size(); ++i ) {
        fheroes2::Text( lines[i], font ).draw( x + portrait.width() + 11, y + ( size.height - textHeight ) / 2 + 2 + static_cast<int32_t>( i ) * lineHeight, canvas );
    }
}
