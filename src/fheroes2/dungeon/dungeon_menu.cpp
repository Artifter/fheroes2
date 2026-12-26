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

#include "dungeon_menu.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "audio.h"
#include "audio_manager.h"
#include "battle_animation.h"
#include "cursor.h"
#include "dungeon_art.h"
#include "dungeon_canvas.h"
#include "dungeon_enemies.h"
#include "dungeon_feats.h"
#include "dungeon_heroes.h"
#include "dungeon_hud_art.h"
#include "dungeon_items.h"
#include "dungeon_map.h"
#include "dungeon_map_rooms.h"
#include "dungeon_save.h"
#include "dungeon_story.h"
#include "game_assets.h"
#include "icn.h"
#include "image.h"
#include "image_palette.h"
#include "localevent.h"
#include "m82.h"
#include "math_base.h"
#include "monster.h"
#include "monster_anim.h"
#include "monster_info.h"
#include "mus.h"
#include "settings.h"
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

    // ---------------------------------------------------------------- Colors

    // Colors of the game's palette except for the ones which are animated by the engine.
    constexpr uint8_t colorBlack{ 36 };
    // It looks the same. Only changed pixels of the canvas are shown above the floor, so black elements on a black place need another black.
    constexpr uint8_t colorOtherBlack{ 0 };
    constexpr uint8_t colorWhite{ 10 };
    constexpr uint8_t colorGoldBright{ 111 };
    constexpr uint8_t colorGold{ 117 };
    constexpr uint8_t colorGoldDark{ 124 };
    constexpr uint8_t colorStone{ 26 };
    constexpr uint8_t colorRed{ 187 };
    // Violet.
    constexpr uint8_t colorGem{ 134 };

    using ColorTable = std::array<uint8_t, 256>;

    // Moves every color of the palette to the given one. The strength is in percents.
    ColorTable makeColorTable( const int32_t red, const int32_t green, const int32_t blue, const int32_t strength )
    {
        const fheroes2::RGB * palette = fheroes2::getRGBGamePalette();

        const auto mix = [strength]( const int32_t from, const int32_t to ) { return static_cast<uint8_t>( ( from * 4 * ( 100 - strength ) + to * strength ) / 100 ); };

        ColorTable table{};
        for ( size_t i = 0; i < table.size(); ++i ) {
            if ( strength <= 0 ) {
                table[i] = static_cast<uint8_t>( i );
                continue;
            }

            table[i] = fheroes2::GetColorId( mix( palette[i].r, red ), mix( palette[i].g, green ), mix( palette[i].b, blue ) );
        }

        return table;
    }

    // The strength is from 0 (nothing changes) to 'levels' (black).
    constexpr int32_t darkLevels{ 16 };

    const ColorTable & getDarkTable( const int32_t level )
    {
        static const std::array<ColorTable, darkLevels + 1> tables = []() {
            std::array<ColorTable, darkLevels + 1> result{};
            for ( int32_t i = 0; i <= darkLevels; ++i ) {
                result[static_cast<size_t>( i )] = makeColorTable( 0, 0, 0, i * 100 / darkLevels );
            }
            return result;
        }();

        return tables[static_cast<size_t>( std::clamp( level, 0, darkLevels ) )];
    }

    // Everything becomes red but stays recognizable.
    const ColorTable & getRedTable()
    {
        static const ColorTable table = []() {
            const fheroes2::RGB * palette = fheroes2::getRGBGamePalette();

            // Colors from 180 to 196 are red ones from light to dark.
            ColorTable result{};
            for ( size_t i = 0; i < result.size(); ++i ) {
                const int32_t brightness = ( palette[i].r * 30 + palette[i].g * 59 + palette[i].b * 11 ) / 100;
                result[i] = static_cast<uint8_t>( 195 - brightness * 13 / 63 );
            }
            return result;
        }();

        return table;
    }

    const ColorTable & getGrayTable()
    {
        static const ColorTable table = []() {
            const fheroes2::RGB * palette = fheroes2::getRGBGamePalette();

            ColorTable result{};
            for ( size_t i = 0; i < result.size(); ++i ) {
                const int32_t brightness = ( palette[i].r * 30 + palette[i].g * 59 + palette[i].b * 11 ) * 4 / 100;
                const uint8_t gray = static_cast<uint8_t>( brightness * 3 / 4 );
                result[i] = fheroes2::GetColorId( gray, gray, gray );
            }
            return result;
        }();

        return table;
    }

    const ColorTable & getWhiteTable()
    {
        static const ColorTable table = makeColorTable( 255, 245, 200, 60 );
        return table;
    }

    // Ordered dithering makes smooth transitions possible even with 256 colors. The result is from 0 to 15.
    int32_t getDither( const int32_t x, const int32_t y )
    {
        static constexpr std::array<uint8_t, 16> matrix{ 0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5 };
        return matrix[static_cast<size_t>( ( y & 3 ) * 4 + ( x & 3 ) )];
    }

    // ---------------------------------------------------------------- Shapes

    Rect clip( const Image & image, const Rect & area )
    {
        const int32_t x = std::max( area.x, 0 );
        const int32_t y = std::max( area.y, 0 );
        const int32_t right = std::min( area.x + area.width, image.width() );
        const int32_t bottom = std::min( area.y + area.height, image.height() );

        return { x, y, std::max( right - x, 0 ), std::max( bottom - y, 0 ) };
    }

    void applyTable( Image & image, const Rect & area, const ColorTable & table )
    {
        const Rect roi = clip( image, area );
        for ( int32_t y = roi.y; y < roi.y + roi.height; ++y ) {
            uint8_t * line = image.image() + static_cast<ptrdiff_t>( y ) * image.width() + roi.x;
            for ( int32_t x = 0; x < roi.width; ++x ) {
                const uint8_t color = table[line[x]];
                line[x] = color == line[x] && color == colorBlack ? colorOtherBlack : color;
            }
        }
    }

    void fill( Image & image, const int32_t x, const int32_t y, const int32_t width, const int32_t height, const uint8_t color )
    {
        const Rect roi = clip( image, { x, y, width, height } );
        for ( int32_t row = roi.y; row < roi.y + roi.height; ++row ) {
            uint8_t * line = image.image() + static_cast<ptrdiff_t>( row ) * image.width() + roi.x;
            for ( int32_t column = 0; column < roi.width; ++column ) {
                line[column] = color == colorBlack && line[column] == colorBlack ? colorOtherBlack : color;
            }
        }
    }

    void drawFrame( Image & image, const Rect & area, const uint8_t color )
    {
        fill( image, area.x, area.y, area.width, 1, color );
        fill( image, area.x, area.y + area.height - 1, area.width, 1, color );
        fill( image, area.x, area.y, 1, area.height, color );
        fill( image, area.x + area.width - 1, area.y, 1, area.height, color );
    }

    // The common look of all elements: dark transparent stone with a thin frame.
    void drawPanel( Image & image, const Rect & area, const uint8_t color = colorGoldDark, const int32_t darkness = 12 )
    {
        applyTable( image, area, getDarkTable( darkness ) );
        drawFrame( image, area, colorBlack );
        drawFrame( image, { area.x + 1, area.y + 1, area.width - 2, area.height - 2 }, color );
        drawFrame( image, { area.x + 2, area.y + 2, area.width - 4, area.height - 4 }, colorBlack );

        // The same gems as HudArt has.
        for ( const int32_t x : { area.x + 1, area.x + area.width - 2 } ) {
            for ( const int32_t y : { area.y + 1, area.y + area.height - 2 } ) {
                fill( image, x - 1, y - 1, 3, 3, colorBlack );
                fill( image, x - 1, y, 3, 1, color );
                fill( image, x, y - 1, 1, 3, color );
                fill( image, x, y, 1, 1, colorGem );
            }
        }
    }

    // The background of slots and buttons. The bigger the darkness the darker it is.
    void drawStone( Image & image, const Rect & area, const int32_t darkness )
    {
        const Image & stone = Assets::getImage( ICN::STONEBAK_EVIL, 0 );
        fheroes2::Copy( stone, area.x % 100, area.y % 100, image, area.x, area.y, std::min( area.width, stone.width() - 100 ), area.height );
        applyTable( image, area, getDarkTable( darkness ) );
    }

    void drawSprite( const Image & sprite, Image & image, const int32_t x, const int32_t y )
    {
        fheroes2::Blit( sprite, image, x, y );
    }

    // Small pictures which do not exist in the game. A digit is a color from the list, a dot is nothing.
    template <size_t height>
    void drawPattern( Image & image, const int32_t x, const int32_t y, const std::array<const char *, height> & pattern, const std::array<uint8_t, 5> & colors )
    {
        for ( size_t row = 0; row < height; ++row ) {
            const char * line = pattern[row];
            for ( int32_t column = 0; line[column] != 0; ++column ) {
                if ( line[column] != '.' ) {
                    fill( image, x + column, y + static_cast<int32_t>( row ), 1, 1, colors[static_cast<size_t>( line[column] - '0' )] );
                }
            }
        }
    }

    void drawHeart( Image & image, const int32_t x, const int32_t y, const bool isGray = false )
    {
        static constexpr std::array<const char *, 12> pattern{ "..000...000..", ".01110.01110.", "0133110111110", "0131111111110", "0111111111120", "0111111111120",
                                                               ".01111111120.", "..011111120..", "...0111120...", "....01120....", ".....020.....", "......0......" };
        drawPattern( image, x, y, pattern, isGray ? std::array<uint8_t, 5>{ 36, 24, 28, 14, 0 } : std::array<uint8_t, 5>{ 36, 187, 192, 176, 0 } );
    }

    void drawCoin( Image & image, const int32_t x, const int32_t y )
    {
        static constexpr std::array<const char *, 12> pattern{ "...000000...", "..01111110..", ".0133333320.", "013344444120", "013444444120", "013444444120",
                                                               "013444444120", "013444444120", "011444441120", ".0211111220.", "..02222220..", "...000000..." };
        drawPattern( image, x, y, pattern, { 36, 115, 123, 109, 119 } );
    }

    void drawPadlock( Image & image, const int32_t x, const int32_t y )
    {
        static constexpr std::array<const char *, 15> pattern{ "...000000...", "..01111110..", ".0110000110.", ".010....010.", ".010....010.",
                                                               "000000000000", "013333333320", "013111111120", "013110011120", "013110011120",
                                                               "013111011120", "013110011120", "013111111120", "012222222220", "000000000000" };
        drawPattern( image, x, y, pattern, { 36, 117, 124, 111, 0 } );
    }

    void drawTick( Image & image, const int32_t x, const int32_t y )
    {
        static constexpr std::array<const char *, 10> pattern{ ".........000", "........0110", ".......01110", "000...01110.", "0110.01110..",
                                                               "0111011110..", ".01111110...", "..011110....", "...0110.....", "....00......" };
        drawPattern( image, x, y, pattern, { 36, 111, 0, 0, 0 } );
    }

    // ---------------------------------------------------------------- Text

    // There is enough space for a bigger font.
    bool isBigCanvas( const Image & canvas )
    {
        return canvas.height() >= 700 && canvas.width() >= 1000;
    }

    FontType getTextFont( const Image & canvas, const FontColor color = FontColor::WHITE )
    {
        return { isBigCanvas( canvas ) ? FontSize::NORMAL : FontSize::SMALL, color };
    }

    enum class Align : uint8_t
    {
        LEFT,
        CENTER,
        RIGHT
    };

    void drawText( Image & image, const std::string & text, const FontType font, const int32_t x, const int32_t y, const Align align = Align::LEFT )
    {
        if ( text.empty() ) {
            return;
        }

        const fheroes2::Text object( text, font );
        int32_t offset = 0;
        if ( align != Align::LEFT ) {
            offset = align == Align::CENTER ? object.width() / 2 : object.width();
        }

        object.draw( x - offset, y, image );
    }

    int32_t getTextWidth( const std::string & text, const FontType font )
    {
        return fheroes2::Text( text, font ).width();
    }

    // The text is readable on any background.
    void drawOutlinedImage( const Image & text, Image & image, const int32_t x, const int32_t y )
    {
        const uint8_t * transform = text.transform();
        for ( int32_t row = 0; row < text.height(); ++row ) {
            for ( int32_t column = 0; column < text.width(); ++column, ++transform ) {
                if ( *transform == 0 ) {
                    fill( image, x + column - 1, y + row - 1, 3, 3, colorBlack );
                }
            }
        }

        drawSprite( text, image, x, y );
    }

    std::vector<std::string> splitText( const std::string & text, const FontType font, const int32_t maxWidth )
    {
        std::vector<std::string> lines;
        std::string line;
        size_t position = 0;

        while ( position < text.size() ) {
            size_t end = text.find( ' ', position );
            if ( end == std::string::npos ) {
                end = text.size();
            }

            const std::string word = text.substr( position, end - position );
            position = end + 1;

            const std::string longer = line.empty() ? word : line + ' ' + word;
            if ( line.empty() || getTextWidth( longer, font ) <= maxWidth ) {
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

    int32_t getLineHeight( const FontType font )
    {
        switch ( font.size ) {
        case FontSize::SMALL:
            return 11;
        case FontSize::LARGE:
            return 30;
        default:
            break;
        }

        return 17;
    }

    // Returns the height of the text. Nothing is drawn if there is no image.
    int32_t drawWrappedText( Image * image, const std::string & text, const FontType font, const int32_t x, const int32_t y, const int32_t maxWidth,
                             const Align align = Align::LEFT, const size_t maxLines = 100 )
    {
        const std::vector<std::string> lines = splitText( text, font, maxWidth );
        const size_t count = std::min( lines.size(), maxLines );

        if ( image != nullptr ) {
            const int32_t left = align == Align::LEFT ? x : ( align == Align::CENTER ? x + maxWidth / 2 : x + maxWidth );
            for ( size_t i = 0; i < count; ++i ) {
                drawText( *image, lines[i], font, left, y + static_cast<int32_t>( i ) * getLineHeight( font ), align );
            }
        }

        return static_cast<int32_t>( count ) * getLineHeight( font );
    }

    Image makeTextImage( const std::string & text, const FontType font )
    {
        const fheroes2::Text object( text, font );
        const Rect area = object.area();

        Image image( std::max( area.width, object.width() ) + 4, std::max( area.height + std::max( area.y, 0 ), object.height() ) + 4 );
        image.reset();
        object.draw( 2, 2, image );

        return image;
    }

    Image makeOutlinedTextImage( const std::string & text, const FontType font )
    {
        const Image source = makeTextImage( text, font );

        Image image( source.width(), source.height() );
        image.reset();

        for ( int32_t y = 1; y < source.height() - 1; ++y ) {
            for ( int32_t x = 1; x < source.width() - 1; ++x ) {
                if ( source.transform()[y * source.width() + x] == 0 ) {
                    fheroes2::Fill( image, x - 1, y - 1, 3, 3, colorBlack );
                }
            }
        }

        drawSprite( source, image, 0, 0 );
        return image;
    }

    void drawOutlinedText( Image & image, const std::string & text, const FontType font, const int32_t x, const int32_t y, const Align align = Align::LEFT )
    {
        if ( text.empty() ) {
            return;
        }

        const int32_t width = getTextWidth( text, font );
        const int32_t offset = align == Align::LEFT ? 0 : ( align == Align::CENTER ? width / 2 : width );
        drawOutlinedImage( makeTextImage( text, font ), image, x - offset - 2, y - 2 );
    }

    // Big pixels.
    Image scaleImage( const Image & image, const double scale )
    {
        Image result( std::max( 1, static_cast<int32_t>( image.width() * scale ) ), std::max( 1, static_cast<int32_t>( image.height() * scale ) ) );
        result.reset();
        fheroes2::Resize( image, result );
        return result;
    }

    std::string replaceNumber( std::string text, const char * pattern, const int32_t value )
    {
        StringReplace( text, pattern, value );
        return text;
    }

    std::string replaceText( std::string text, const char * pattern, const std::string & value )
    {
        StringReplace( text, pattern, value );
        return text;
    }

    FontType largeGold()
    {
        return { FontSize::LARGE, FontColor::GOLDEN_GRADIENT };
    }

    FontType largeSilver()
    {
        return { FontSize::LARGE, FontColor::SILVER_GRADIENT };
    }

    // ---------------------------------------------------------------- Fire

    // Only for effects, it must never touch the generator of the game.
    uint32_t getNoise()
    {
        static uint32_t state = 0x9E3779B9;
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return state;
    }

    // A burning flame made of pixels. The position is the middle of its bottom line, the time is in milliseconds, the strength is from 0 to 1.
    void drawFlame( Image & image, const int32_t centerX, const int32_t bottomY, const int32_t width, const int32_t height, const double timeMs, const double strength )
    {
        // From the edge to the center.
        static constexpr std::array<uint8_t, 11> colors{ 211, 208, 207, 206, 205, 203, 201, 199, 109, 108, 10 };

        if ( strength <= 0 ) {
            return;
        }

        const double time = timeMs / 1000 + centerX * 0.37;
        const double tip = std::max( ( 0.80 + 0.12 * std::sin( time * 7.3 ) + 0.08 * std::sin( time * 12.1 + 1 ) ) * strength, 0.05 );

        for ( int32_t y = 0; y < height; ++y ) {
            const double level = ( y + 0.5 ) / height / tip;
            if ( level >= 1 ) {
                break;
            }

            const double half = width * 0.43 * std::sin( 3.14159 * std::pow( level * 0.86 + 0.14, 0.62 ) ) * ( 0.55 + 0.45 * strength );
            const double shift = width * 0.2 * level * ( std::sin( level * 5 - time * 9 ) + 0.5 * std::sin( level * 9 - time * 14 + 2 ) );

            for ( int32_t x = -width / 2; x <= width / 2; ++x ) {
                const double distance = std::abs( x - shift ) / std::max( half, 0.01 );
                if ( distance >= 1 ) {
                    continue;
                }

                const double heat = ( 1 - std::pow( distance, 1.6 ) ) * ( 1.08 - 0.9 * level ) + 0.08 * ( 1 - level );
                const size_t index = static_cast<size_t>( std::clamp( heat * static_cast<double>( colors.size() ), 0.0, static_cast<double>( colors.size() - 1 ) ) );
                fill( image, centerX + x, bottomY - y, 1, 1, colors[index] );
            }
        }

        // Sparks.
        for ( int32_t i = 0; i < 3; ++i ) {
            const double cycle = time * 0.8 + i * 0.37;
            const double phase = cycle - std::floor( cycle );
            const double angle = std::floor( cycle ) * 2.4 + i;
            if ( phase < 0.8 * strength ) {
                fill( image, centerX + static_cast<int32_t>( std::sin( angle + phase * 3 ) * width * 0.45 ), bottomY - static_cast<int32_t>( height * ( 0.4 + phase ) ),
                      1, 1, phase < 0.4 ? 202 : 207 );
            }
        }
    }

    // ---------------------------------------------------------------- Pictures of items, enemies and so on

    const Image & getSmallArtifact( const int32_t itemId )
    {
        return Assets::getImage( ICN::ARTFX, static_cast<uint32_t>( std::max( getItem( itemId ).artifactId - 1, 0 ) ) );
    }

    const Image & getBigArtifact( const int32_t itemId )
    {
        return Assets::getImage( ICN::ARTIFACT, static_cast<uint32_t>( std::max( getItem( itemId ).artifactId, 0 ) ) );
    }

    const Image & getConsumableImage( const int32_t consumable )
    {
        // Mercury, sulfur and crystals.
        static constexpr std::array<uint32_t, 3> indexes{ 1, 3, 4 };
        return Assets::getImage( ICN::RESOURCE, indexes[static_cast<size_t>( std::clamp( consumable, 0, 2 ) )] );
    }

    const char * getConsumableName( const int32_t consumable )
    {
        switch ( static_cast<Consumable>( consumable ) ) {
        case Consumable::MERCURY:
            return _( "Mercury" );
        case Consumable::SULFUR:
            return _( "Sulfur" );
        default:
            break;
        }

        return _( "Crystal" );
    }

    const char * getConsumableDescription( const int32_t consumable )
    {
        switch ( static_cast<Consumable>( consumable ) ) {
        case Consumable::MERCURY:
            return _( "Drink it to heal." );
        case Consumable::SULFUR:
            return _( "A bomb. Drop it and run: it explodes in 2 turns." );
        default:
            break;
        }

        return _( "Freezes every enemy you see." );
    }

    const Image & getAbilityImage( const HeroType type )
    {
        uint32_t index = 14;
        switch ( type ) {
        case HeroType::PIKEMAN:
            index = 14;
            break;
        case HeroType::WOLF:
            index = 21;
            break;
        case HeroType::ELF:
            index = 38;
            break;
        case HeroType::VAMPIRE:
            index = 32;
            break;
        case HeroType::ROGUE:
            index = 1;
            break;
        case HeroType::MAGE:
            index = 8;
            break;
        default:
            break;
        }

        return Assets::getImage( ICN::SPELLS, index );
    }

    const char * getThemeName( const Theme theme )
    {
        switch ( theme ) {
        case Theme::CRYPT:
            return _( "The Crypt" );
        case Theme::WARRENS:
            return _( "The Warrens" );
        default:
            break;
        }

        return _( "The Furnace" );
    }

    const char * getStatusName( const Status status )
    {
        switch ( status ) {
        case Status::STUN:
            return _( "stunned" );
        case Status::FROZEN:
            return _( "frozen" );
        case Status::BURNING:
            return _( "burning" );
        case Status::POISON:
            return _( "poisoned" );
        case Status::FEAR:
            return _( "scared" );
        case Status::CHARM:
            return _( "charmed" );
        case Status::MARK:
            return _( "marked" );
        default:
            break;
        }

        return "";
    }

    std::string getEnemyName( const World & world, const int32_t actorId )
    {
        for ( const Actor & enemy : world.enemies ) {
            if ( enemy.id == actorId && enemy.kind >= 0 ) {
                return _( getEnemy( enemy.kind ).name );
            }
        }

        return {};
    }

    // Draws the picture in the middle of the area. Bigger pictures are made smaller.
    void drawFittedImage( Image & image, const Image & picture, const Rect & area )
    {
        if ( picture.width() <= area.width && picture.height() <= area.height ) {
            drawSprite( picture, image, area.x + ( area.width - picture.width() ) / 2, area.y + ( area.height - picture.height() ) / 2 );
            return;
        }

        const double scale = std::min( static_cast<double>( area.width ) / picture.width(), static_cast<double>( area.height ) / picture.height() );
        const Image small = scaleImage( picture, scale );
        drawSprite( small, image, area.x + ( area.width - small.width() ) / 2, area.y + ( area.height - small.height() ) / 2 );
    }
}

// ---------------------------------------------------------------- HUD

namespace
{
    constexpr double logTime{ 6000 };
    constexpr double logFadeTime{ 1200 };
    constexpr double bannerFadeTime{ 160 };
    constexpr double itemBannerTime{ 3400 };
    constexpr double floorBannerTime{ 2200 };
    constexpr double flashTime{ 450 };
    constexpr double goalBannerTime{ 4200 };
    constexpr double goalSlideTime{ 220 };
    constexpr double hurtDuration{ 380 };
    constexpr double comboPopTime{ 260 };

    constexpr int32_t lowTorch{ 25 };

    constexpr int32_t margin{ 6 };
    constexpr int32_t slotSize{ 44 };

    struct LogLine
    {
        std::string text;
        double time{ 0 };
    };

    struct HudState
    {
        std::vector<LogLine> log;

        // A big text in the middle of the screen, for example the name of a new item and what it does.
        std::string bannerTitle;
        std::string bannerText;
        int32_t bannerItemId{ 0 };
        double bannerTime{ 0 };

        double time{ 0 };
        double comboTime{ 0 };
        double hurtTime{ 0 };
        std::vector<std::pair<int32_t, double>> itemFlashes;

        double hp{ 0 };
        double torch{ 0 };
        double hpFlash{ 0 };
        double goldFlash{ 0 };
        double keyFlash{ 0 };
        double abilityFlash{ 0 };
        std::array<double, 3> consumableFlashes{};

        int32_t lastGold{ 0 };
        int32_t lastKeys{ 0 };
        int32_t lastCooldown{ 0 };
        std::array<int32_t, 3> lastConsumables{};

        int32_t combo{ 0 };
        int32_t comboMaxTurns{ 1 };

        // How long the banner is shown.
        double bannerDuration{ 0 };
        bool isBannerRed{ false };

        std::map<int32_t, double> bossHp;

        // Goals that were reached and still have to be shown one after another.
        std::vector<const FeatInfo *> goals;
        double goalTime{ 0 };

        Point cursor{ -1, -1 };
        double cursorTime{ 100000 };
    };

    void decrease( double & time, const double deltaTime )
    {
        time = std::max( time - deltaTime, 0.0 );
    }

    void approach( double & value, const double target, const double deltaTime, const double time )
    {
        value += ( target - value ) * std::min( deltaTime / time, 1.0 );
        if ( std::abs( value - target ) < 0.02 ) {
            value = target;
        }
    }

    // What is written in the small box about the thing next to the hero or under the mouse cursor.
    struct Info
    {
        const Image * image{ nullptr };
        std::string title;
        std::string text;
        std::string details;
        int32_t goldPrice{ 0 };
        int32_t healthPrice{ 0 };

        bool isEmpty() const
        {
            return title.empty();
        }
    };

    // The description of an artifact with its family, for example "... (Fire: 2 of 3)".
    std::string getDescription( const World & world, const int32_t itemId )
    {
        const ItemInfo & item = getItem( itemId );
        std::string text = _( item.description );
        if ( const int32_t combinationId = getNextCombination( world, itemId ); combinationId > 0 && !world.hasItem( itemId ) ) {
            text += ' ';
            text += _( "Together with %{name}:" );
            const size_t position = text.find( "%{name}" );
            if ( position != std::string::npos ) {
                text.replace( position, 7, _( getItem( getPartner( combinationId, itemId ) ).name ) );
            }
            text += ' ';
            text += _( getItem( combinationId ).name );
            text += '!';
        }
        if ( item.family == Family::NONE || item.isTransformation ) {
            return text;
        }

        const int32_t count = countFamily( world, item.family );
        const int32_t transformationId = getTransformation( item.family );

        text += " (";
        text += _( getFamilyName( item.family ) );
        text += ": ";
        if ( world.hasItem( transformationId ) ) {
            text += _( getItem( transformationId ).name );
        }
        else {
            text += replaceNumber( replaceNumber( _( "%{number} of %{count}" ), "%{number}", count ), "%{count}", transformationSize );
        }
        text += ')';
        return text;
    }

    Info getPickupInfo( const World & world, const Pickup & pickup )
    {
        Info info;
        info.goldPrice = world.getPrice( pickup );
        info.healthPrice = pickup.healthPrice;

        switch ( pickup.type ) {
        case PickupType::ARTIFACT: {
            const ItemInfo & item = getItem( pickup.itemId );
            info.image = &getBigArtifact( pickup.itemId );
            info.title = _( item.name );
            info.text = getDescription( world, item.id );

            // Other ones disappear. There is nothing to choose from if it is the last one.
            const bool isChoice = pickup.group != 0 && std::any_of( world.floor.pickups.begin(), world.floor.pickups.end(), [&pickup]( const Pickup & other ) {
                                      return other.group == pickup.group && other.pos != pickup.pos;
                                  } );
            if ( isChoice ) {
                info.details = _( "You can take only one." );
            }
            break;
        }
        case PickupType::CONSUMABLE:
            info.image = &getConsumableImage( pickup.value );
            info.title = getConsumableName( pickup.value );
            info.text = getConsumableDescription( pickup.value );
            break;
        case PickupType::GOLD:
            info.title = replaceNumber( _( "%{count} gold" ), "%{count}", pickup.value );
            break;
        case PickupType::HEART:
            info.title = _( "Heart" );
            info.text = replaceNumber( _( "Restores %{count} health." ), "%{count}", pickup.value );
            break;
        case PickupType::OIL:
            info.title = _( "Oil" );
            info.text = _( "Your torch burns longer." );
            break;
        case PickupType::KEY:
            info.title = _( "Key" );
            info.text = _( "Opens one locked door or one cage." );
            break;
        case PickupType::CHEST:
            if ( pickup.value == 2 ) {
                info.title = _( "Cursed chest" );
                info.text = _( "A rare artifact is inside. Whoever opens it wakes up everybody on this floor." );
                break;
            }
            info.title = _( "Chest" );
            info.text = _( "Walk into it to open." );
            break;
        default:
            break;
        }

        return info;
    }

    Info getActorInfo( const Actor & actor )
    {
        Info info;
        if ( actor.kind < 0 || !actor.isAlive() ) {
            return info;
        }

        const EnemyInfo & enemy = getEnemy( actor.kind );
        info.title = getActorName( actor );

        if ( actor.isAlly || actor.has( Status::CHARM ) ) {
            info.text = _( "Fights for you." );
        }
        else if ( !actor.isAwake ) {
            info.text = _( "Asleep. It has not noticed you yet." );
        }
        else if ( getRecords().isRealTime && enemy.fastDescription[0] != 0 ) {
            info.text = _( enemy.fastDescription );
        }
        else if ( enemy.description[0] != 0 ) {
            info.text = _( enemy.description );
        }
        else if ( actor.isGhost ) {
            info.text = _( "Goes through walls." );
        }
        else if ( actor.isFlying ) {
            info.text = _( "Flies over chasms and traps." );
        }
        else if ( actor.isHeavy ) {
            info.text = _( "Too heavy to be pushed." );
        }

        if ( actor.trait != Trait::NONE ) {
            info.text = std::string( _( getTraitDescription( actor.trait ) ) ) + ' ' + info.text;
        }

        info.details = replaceNumber( replaceNumber( _( "Health %{hp}/%{max}" ), "%{hp}", actor.hp ), "%{max}", actor.maxHp );
        info.details += "   ";
        info.details += replaceNumber( _( "Hits for %{damage}" ), "%{damage}", std::max( actor.damage, actor.intent.damage ) );

        for ( size_t i = 0; i < actor.statuses.size(); ++i ) {
            const Status status = static_cast<Status>( i );
            if ( actor.has( status ) ) {
                info.details += "   ";
                info.details += getStatusName( status );
            }
        }

        return info;
    }

    Info getCellInfo( const World & world, const Pos & pos )
    {
        Info info;
        const Cell & cell = world.floor.at( pos );

        switch ( cell.type ) {
        case TileType::CRACKED_WALL:
            info.title = _( "Cracked wall" );
            info.text = _( "There is something behind it. A bomb will break it." );
            return info;
        case TileType::LOCKED_DOOR:
            info.title = _( "Locked door" );
            info.text = world.keys > 0 ? _( "Walk into it to use a key." ) : _( "You need a key." );
            return info;
        case TileType::CLOSED_BARS:
            info.title = _( "Bars" );
            info.text = _( "They open when all enemies here are dead." );
            return info;
        case TileType::STAIRS:
            info.title = _( "Stairs down" );
            info.text = world.depth >= floorCount ? _( "The way out." ) : _( "They lead to the next floor. There is no way back." );
            return info;
        case TileType::CHASM:
            info.title = _( "Chasm" );
            info.text = _( "Push enemies into it. If you jump, you land on the next floor and get hurt." );
            return info;
        case TileType::CRUMBLING:
            info.title = _( "Crumbling floor" );
            info.text = _( "It breaks when you leave it. Other creatures fall as well." );
            return info;
        case TileType::OBJECT: {
            const Fixture * fixture = getFixture( world.floor, pos );
            if ( fixture != nullptr ) {
                const FixtureInfo fixtureInfo = getFixtureInfo( world, *fixture );
                info.title = fixtureInfo.title;
                info.text = fixtureInfo.text;
                Pickup game;
                game.goldPrice = fixtureInfo.goldPrice;
                info.goldPrice = world.getPrice( game );
            }
            return info;
        }
        case TileType::SPIKES:
            info.title = _( "Spikes" );
            info.text = cell.variant == 0 ? _( "They hurt everyone who steps on them." ) : _( "They go up and down. Pass when they are down." );
            return info;
        default:
            break;
        }

        if ( cell.torch == WallTorch::BURNING ) {
            info.title = _( "Burning torch" );
            info.text = _( "Walk into it to take the fire for your own torch." );
            return info;
        }

        if ( cell.fire > 0 ) {
            info.title = _( "Fire" );
            info.text = _( "Burns everyone who stands in it." );
        }
        else if ( cell.poison > 0 ) {
            info.title = _( "Poison cloud" );
            info.text = _( "Poisons everyone who breathes it." );
        }
        else if ( cell.ice > 0 ) {
            info.title = _( "Ice" );
            info.text = _( "Slippery." );
        }
        else if ( cell.type == TileType::WATER ) {
            info.title = _( "Water" );
            info.text = _( "Too deep to walk. Throw enemies there: water puts out fire and spreads lightning." );
        }

        return info;
    }

    // Returns an empty string if the floor is ordinary.
    std::string getFloorEventText( const World & world )
    {
        switch ( world.floor.event ) {
        case FloorEvent::DARKNESS:
            return _( "Darkness" );
        case FloorEvent::FLOOD:
            return replaceNumber( _( "Next wave: %{count}" ), "%{count}", world.floor.eventTurns );
        case FloorEvent::INVASION:
            return _( "Invasion" );
        case FloorEvent::GOLD_RUSH:
            return world.floor.eventTurns > 0 ? replaceNumber( _( "Gold melts in: %{count}" ), "%{count}", world.floor.eventTurns ) : std::string();
        default:
            return {};
        }
    }

    // Everything that is visible there.
    Info getTileInfo( const World & world, const Pos & pos )
    {
        const Cell & cell = world.floor.at( pos );
        if ( !cell.isExplored ) {
            return {};
        }

        if ( cell.isVisible ) {
            for ( const Actor & enemy : world.enemies ) {
                if ( enemy.pos == pos && enemy.isAlive() ) {
                    return getActorInfo( enemy );
                }
            }
        }

        for ( const Pickup & pickup : world.floor.pickups ) {
            if ( pickup.pos == pos ) {
                return getPickupInfo( world, pickup );
            }
        }

        return getCellInfo( world, pos );
    }

    // Only things that need a decision are described when the hero is next to them.
    Info getNeighbourInfo( const World & world )
    {
        std::vector<Pos> positions{ world.hero.pos, world.hero.pos + world.hero.facing };
        for ( const Pos & direction : directions4 ) {
            positions.push_back( world.hero.pos + direction );
        }

        for ( const Pos & pos : positions ) {
            for ( const Pickup & pickup : world.floor.pickups ) {
                if ( pickup.pos == pos
                     && ( ( pickup.type == PickupType::CHEST && pickup.value == 2 ) || pickup.type == PickupType::ARTIFACT || pickup.type == PickupType::CONSUMABLE
                          || pickup.goldPrice > 0 || pickup.healthPrice > 0 ) ) {
                    return getPickupInfo( world, pickup );
                }
            }
        }

        for ( const Pos & pos : positions ) {
            for ( const Actor & enemy : world.enemies ) {
                if ( enemy.pos == pos && enemy.isAlive() && !enemy.isBoss ) {
                    return getActorInfo( enemy );
                }
            }
        }

        for ( const Pos & pos : positions ) {
            const Cell & cell = world.floor.at( pos );
            const bool isInteresting = cell.type == TileType::OBJECT || cell.type == TileType::CRACKED_WALL || cell.type == TileType::LOCKED_DOOR
                                       || cell.type == TileType::STAIRS || cell.type == TileType::CHASM
                                       || ( cell.torch == WallTorch::BURNING && world.torch < maxTorch * 3 / 4 );
            if ( isInteresting && cell.isExplored ) {
                return getCellInfo( world, pos );
            }
        }

        return {};
    }

    int32_t getInfoWidth( const Image & canvas )
    {
        return std::clamp( canvas.width() - 2 * 184, 260, isBigCanvas( canvas ) ? 460 : 380 );
    }

    void drawInfo( Image & canvas, const World & world, const Info & info, const int32_t bottom )
    {
        const int32_t width = getInfoWidth( canvas );
        const int32_t imageWidth = info.image != nullptr ? 44 : 0;
        const int32_t textWidth = width - 16 - imageWidth;

        const FontType textFont = getTextFont( canvas );
        const FontType detailsFont = getTextFont( canvas, FontColor::YELLOW );

        std::string price;
        if ( info.goldPrice > 0 ) {
            price = std::to_string( info.goldPrice );
        }
        else if ( info.healthPrice > 0 ) {
            price = replaceNumber( _( "-%{count} max health" ), "%{count}", info.healthPrice );
        }

        const int32_t priceWidth = price.empty() ? 0 : getTextWidth( price, FontType::normalWhite() ) + 20;

        int32_t height = 8 + 17 + drawWrappedText( nullptr, info.text, textFont, 0, 0, textWidth );
        if ( !info.details.empty() ) {
            height += drawWrappedText( nullptr, info.details, detailsFont, 0, 0, textWidth );
        }
        height = std::max( height + 4, info.image != nullptr ? 52 : 0 );

        const Rect area{ ( canvas.width() - width ) / 2, bottom - height, width, height };
        drawPanel( canvas, area, colorGoldDark, 14 );

        if ( info.image != nullptr ) {
            drawFittedImage( canvas, *info.image, { area.x + 5, area.y + ( area.height - 42 ) / 2, 42, 42 } );
        }

        const int32_t x = area.x + 8 + imageWidth;
        int32_t y = area.y + 5;

        fheroes2::Text title( info.title, FontType::normalYellow() );
        title.fitToOneRow( textWidth - priceWidth );
        title.draw( x, y, canvas );

        if ( info.goldPrice > 0 ) {
            const bool isEnough = world.gold >= info.goldPrice;
            const int32_t right = area.x + area.width - 8;
            drawText( canvas, price, isEnough ? FontType::normalWhite() : FontType{ FontSize::NORMAL, FontColor::GRAY }, right, y, Align::RIGHT );
            drawCoin( canvas, right - priceWidth + 4, y + 2 );
        }
        else if ( info.healthPrice > 0 ) {
            const int32_t right = area.x + area.width - 8;
            drawText( canvas, price, FontType::normalWhite(), right, y, Align::RIGHT );
            drawHeart( canvas, right - priceWidth + 2, y + 2 );
        }

        y += 18;
        y += drawWrappedText( &canvas, info.text, textFont, x, y, textWidth );
        drawWrappedText( &canvas, info.details, detailsFont, x, y + 1, textWidth );
    }

    // The picture in a slot, the slot itself was drawn by HudArt.
    void drawSlotPicture( Image & canvas, const Rect & area, const Image & picture, const bool isAvailable, const double flash )
    {
        const Rect inside{ area.x + 4, area.y + 4, area.width - 8, area.height - 8 };
        Image image = picture;
        // There is a lot of place on big screens.
        if ( picture.width() * 3 <= inside.width * 2 && picture.height() * 3 <= inside.height * 2 ) {
            image = scaleImage( picture, 1.5 );
        }

        if ( !isAvailable || flash > 0 ) {
            applyTable( image, { 0, 0, image.width(), image.height() }, flash > 0 ? getWhiteTable() : getGrayTable() );
        }
        if ( !isAvailable ) {
            applyTable( image, { 0, 0, image.width(), image.height() }, getDarkTable( 7 ) );
        }
        drawFittedImage( canvas, image, inside );
    }

    // Where everything is. Parts are drawn by two different ways, see Hud::drawArt().
    struct HudLayout
    {
        // The number of pixels of the canvas for one pixel of the art.
        int32_t size{ 1 };
        Point torch;
        Point hearts;
        Rect gauge;
        Point coin;
        Point key;
        int32_t statusBottom{ 0 };

        int32_t mapScale{ 2 };
        Rect map;

        Rect ability;
        std::array<Rect, 3> consumables;
        Rect abilityKey;
        std::array<Rect, 3> consumableKeys;
    };

    Rect getKeyArea( const Rect & slot, const std::string & name, const int32_t size )
    {
        const FontType font = size > 1 ? FontType::normalWhite() : FontType::smallWhite();
        const int32_t width = std::max( getTextWidth( name, font ) + 10, 14 * size ) / size * size;
        const int32_t height = size > 1 ? 20 : 14;
        return { slot.x + ( slot.width - width ) / 2, slot.y + slot.height - height / 3, width, height };
    }

    HudLayout getLayout( const World & world, const int32_t width, const int32_t height )
    {
        HudLayout layout;
        const int32_t size = height >= 700 && width >= 1000 ? 2 : 1;
        layout.size = size;

        layout.torch = { margin + 15 * size, margin + 45 * size };
        layout.hearts = { margin + 33 * size, margin + 2 * size };

        const int32_t hearts = ( std::max( world.stats.maxHp, 1 ) + 1 ) / 2 + ( std::max( world.shield, 0 ) + 1 ) / 2;
        const int32_t rows = ( hearts + HudArt::heartsInRow - 1 ) / HudArt::heartsInRow;
        layout.gauge = { layout.hearts.x + 3 * size, layout.hearts.y + ( rows * 12 + 6 ) * size, 104 * size, 11 * size };
        layout.coin = { layout.hearts.x, layout.gauge.y + layout.gauge.height + 5 * size };
        layout.key = { layout.hearts.x + 58 * size, layout.coin.y + size };
        layout.statusBottom = std::max( layout.coin.y + 13 * size, layout.torch.y );

        const int32_t border = 4 * size;
        layout.mapScale = width >= 900 ? 3 : 2;
        const int32_t mapWidth = std::min( world.floor.width, width / 5 / layout.mapScale ) * layout.mapScale + 2 * border;
        const int32_t mapHeight = std::min( world.floor.height, height / 5 / layout.mapScale ) * layout.mapScale + 2 * border;
        layout.map = { width - margin - mapWidth, margin, ( mapWidth + size - 1 ) / size * size, ( mapHeight + size - 1 ) / size * size };
        layout.map.x = width - margin - layout.map.width;

        const int32_t abilitySize = size > 1 ? 68 : slotSize;
        const int32_t consumableSize = size > 1 ? 56 : 38;
        const int32_t slotBottom = height - margin - 10 * size;
        layout.ability = { margin + 2 * size, slotBottom - abilitySize, abilitySize, abilitySize };
        layout.abilityKey = getKeyArea( layout.ability, _( "Space" ), size );
        for ( int32_t i = 0; i < 3; ++i ) {
            const Rect area{ layout.ability.x + abilitySize + 9 * size + i * ( consumableSize + 4 * size ), slotBottom - consumableSize, consumableSize, consumableSize };
            layout.consumables[static_cast<size_t>( i )] = area;
            layout.consumableKeys[static_cast<size_t>( i )] = getKeyArea( area, std::to_string( i + 1 ), size );
        }

        return layout;
    }

    void drawKeyText( Image & canvas, const std::string & name, const Rect & area, const int32_t size )
    {
        drawText( canvas, name, size > 1 ? FontType::normalWhite() : FontType::smallWhite(), area.x + area.width / 2, area.y + ( size > 1 ? 1 : 2 ), Align::CENTER );
    }

    // Between the slots and the same place at the other side.
    Rect getBossGauge( const HudLayout & layout, const int32_t width, const int32_t bottom )
    {
        const Rect & lastSlot = layout.consumables.back();
        const int32_t side = lastSlot.x + lastSlot.width + 10 * layout.size;
        const int32_t length = std::clamp( width - 2 * side, 200, 480 ) / 2 * 2;
        return { ( width - length ) / 2, bottom - 13 * layout.size, length, 13 * layout.size };
    }

    constexpr int32_t getBossStep( const int32_t size )
    {
        return size > 1 ? 50 : 34;
    }

    // The name of the key on a small plate.
    void drawKeyName( Image & canvas, const std::string & name, const int32_t centerX, const int32_t y )
    {
        const int32_t width = std::max( getTextWidth( name, FontType::smallWhite() ) + 8, 14 );
        const Rect area{ centerX - width / 2, y, width, 13 };
        fill( canvas, area.x, area.y, area.width, area.height, colorBlack );
        fill( canvas, area.x + 1, area.y + 1, area.width - 2, area.height - 2, 29 );
        fill( canvas, area.x + 1, area.y + 1, area.width - 2, 1, 22 );
        drawText( canvas, name, FontType::smallWhite(), centerX, y + 2, Align::CENTER );
    }

    struct MinimapColors
    {
        uint8_t floor;
        uint8_t dark;
    };

    void drawMinimap( Image & canvas, const World & world, const Rect & area, const int32_t scale, const double time )
    {
        const Floor & floor = world.floor;
        const int32_t columns = ( area.width - 6 ) / scale;
        const int32_t rows = ( area.height - 6 ) / scale;

        const auto getStart = []( const int32_t size, const int32_t visible, const int32_t hero ) {
            return size <= visible ? ( size - visible ) / 2 : std::clamp( hero - visible / 2, 0, size - visible );
        };

        const int32_t startX = getStart( floor.width, columns, world.hero.pos.x );
        const int32_t startY = getStart( floor.height, rows, world.hero.pos.y );

        const auto drawPoint = [&canvas, &area, scale, columns, rows, startX, startY]( const Pos & pos, const uint8_t color, const int32_t extra = 0 ) {
            const int32_t x = pos.x - startX;
            const int32_t y = pos.y - startY;
            if ( x >= 0 && y >= 0 && x < columns && y < rows ) {
                fill( canvas, area.x + 3 + x * scale - extra, area.y + 3 + y * scale - extra, scale + 2 * extra, scale + 2 * extra, color );
            }
        };

        for ( int32_t y = startY; y < startY + rows; ++y ) {
            for ( int32_t x = startX; x < startX + columns; ++x ) {
                const Pos pos{ x, y };
                const Cell & cell = floor.at( pos );
                if ( !cell.isExplored || cell.type == TileType::NOTHING ) {
                    continue;
                }

                uint8_t color = cell.isVisible ? 20 : 25;
                switch ( cell.type ) {
                case TileType::WALL:
                case TileType::CRACKED_WALL:
                    color = 32;
                    break;
                case TileType::LOCKED_DOOR:
                    color = 113;
                    break;
                case TileType::CLOSED_BARS:
                    color = 187;
                    break;
                case TileType::CHASM:
                    color = 35;
                    break;
                case TileType::WATER:
                    color = 74;
                    break;
                default:
                    if ( cell.room >= 0 && static_cast<size_t>( cell.room ) < floor.rooms.size() ) {
                        switch ( floor.rooms[static_cast<size_t>( cell.room )].type ) {
                        case RoomType::TREASURE:
                        case RoomType::VAULT:
                            color = cell.isVisible ? 120 : 124;
                            break;
                        case RoomType::SHOP:
                            color = cell.isVisible ? 93 : 97;
                            break;
                        case RoomType::ALTAR:
                        case RoomType::GAMBLING:
                        case RoomType::CURSE:
                        case RoomType::PRISON:
                        case RoomType::DUEL:
                        case RoomType::CRUMBLING:
                        case RoomType::LIBRARY:
                        case RoomType::FORGE:
                        case RoomType::BLADES:
                        case RoomType::COLLAPSE:
                        case RoomType::FLAMES:
                        case RoomType::SIEGE:
                            color = cell.isVisible ? 138 : 142;
                            break;
                        case RoomType::BOSS:
                            color = cell.isVisible ? 190 : 193;
                            break;
                        default:
                            break;
                        }
                    }
                    break;
                }

                drawPoint( pos, color );
                if ( cell.torch == WallTorch::BURNING ) {
                    drawPoint( pos, 206 );
                }
            }
        }

        for ( const Pickup & pickup : floor.pickups ) {
            if ( floor.at( pickup.pos ).isExplored ) {
                const bool isImportant = pickup.type == PickupType::ARTIFACT || pickup.type == PickupType::CHEST || pickup.type == PickupType::KEY;
                drawPoint( pickup.pos, isImportant ? 111 : ( pickup.type == PickupType::HEART ? 179 : 118 ) );
            }
        }

        for ( const Fixture & fixture : floor.fixtures ) {
            if ( floor.at( fixture.pos ).isExplored ) {
                drawPoint( fixture.pos, fixture.type == FixtureType::POWDER_KEG ? 206 : 111 );
            }
        }

        if ( floor.at( floor.stairs ).isExplored ) {
            drawPoint( floor.stairs, colorBlack, 1 );
            drawPoint( floor.stairs, 152 );
        }

        for ( const Actor & enemy : world.enemies ) {
            if ( enemy.isAlive() && floor.at( enemy.pos ).isVisible ) {
                drawPoint( enemy.pos, enemy.isAlly ? 90 : 184, enemy.isBoss ? 1 : 0 );
            }
        }

        if ( std::fmod( time, 800 ) < 550 ) {
            drawPoint( world.hero.pos, colorBlack, 1 );
            drawPoint( world.hero.pos, colorWhite );
        }
    }

    void drawBossText( Image & canvas, HudState & hud, const Actor & boss, const int32_t bottom, const HudLayout & layout, const double deltaTime )
    {
        auto [iter, isNew] = hud.bossHp.try_emplace( boss.id, 0.0 );
        double & shownHp = iter->second;
        approach( shownHp, boss.hp, deltaTime, isNew || shownHp < boss.hp ? 350 : 500 );

        const Rect area = getBossGauge( layout, canvas.width(), bottom );
        drawOutlinedText( canvas, _( getEnemy( boss.kind ).name ), FontType::normalYellow(), canvas.width() / 2, area.y - 18, Align::CENTER );

        const std::string text = std::to_string( std::max( boss.hp, 0 ) ) + " / " + std::to_string( std::max( boss.maxHp, 1 ) );
        const bool isBig = layout.size > 1;
        drawOutlinedText( canvas, text, isBig ? FontType::normalWhite() : FontType::smallWhite(), canvas.width() / 2, area.y + ( area.height - ( isBig ? 16 : 9 ) ) / 2,
                          Align::CENTER );
    }

    // The edges of the screen become red. The strength is from 0 to 1. Pixels are either red or not changed at all.
    void drawRedEdges( Image & canvas, const double strength )
    {
        const int32_t width = canvas.width();
        const int32_t height = canvas.height();
        const int32_t depth = std::min( width, height ) / 7;
        const double factor = std::clamp( strength, 0.0, 1.0 ) * 15 / depth;
        const ColorTable & table = getRedTable();

        for ( int32_t y = 0; y < height; ++y ) {
            uint8_t * line = canvas.image() + static_cast<ptrdiff_t>( y ) * width;
            const int32_t distanceY = std::min( y, height - 1 - y );

            for ( int32_t x = 0; x < width; ++x ) {
                const int32_t distance = std::min( { x, width - 1 - x, distanceY } );
                if ( distance >= depth ) {
                    // Jump to the other side.
                    x = std::max( x, width - depth - 1 );
                    continue;
                }

                if ( static_cast<int32_t>( ( depth - distance ) * factor ) > getDither( x, y ) ) {
                    line[x] = table[line[x]];
                }
            }
        }
    }

    // The width of the parts of the ribbon which are not solid.
    int32_t getRibbonFade( const int32_t width )
    {
        return width / 9;
    }

    // A horizontal stone ribbon which dissolves to the left and to the right. Openness is from 0 to 1. There are no transparent parts, because the floor under them
    // would be shown with bigger pixels.
    void drawRibbon( Image & canvas, const int32_t centerY, const int32_t fullHeight, const double openness, const uint8_t color )
    {
        const Image & stone = Assets::getImage( ICN::STONEBAK_EVIL, 0 );
        const int32_t width = canvas.width();
        const int32_t height = static_cast<int32_t>( fullHeight * openness );
        const int32_t top = centerY - height / 2;
        const int32_t fade = getRibbonFade( width );

        for ( int32_t y = std::max( top, 0 ); y < std::min( top + height, canvas.height() ); ++y ) {
            uint8_t * line = canvas.image() + static_cast<ptrdiff_t>( y ) * width;
            const uint8_t * stoneLine = stone.image() + static_cast<ptrdiff_t>( y % stone.height() ) * stone.width();
            const bool isEdge = y == top + 1 || y == top + height - 2;

            for ( int32_t x = 0; x < width; ++x ) {
                const int32_t distance = std::min( { x, width - 1 - x, fade } );
                if ( distance * 16 / fade <= getDither( x, y ) ) {
                    continue;
                }

                line[x] = isEdge ? color : getDarkTable( 11 )[stoneLine[x % stone.width()]];
            }
        }
    }

    double getRibbonOpenness( const double timeLeft, const double duration )
    {
        const double result = std::min( { ( duration - timeLeft ) / bannerFadeTime, timeLeft / bannerFadeTime, 1.0 } );
        return std::clamp( result, 0.0, 1.0 );
    }
}

// ---------------------------------------------------------------- Goals

namespace
{
    std::string getRewardName( const FeatInfo & feat )
    {
        return feat.hero ? _( getHero( *feat.hero ).name ) : _( getItem( feat.itemId ).name );
    }

    // The picture takes 34 x 34 pixels.
    void drawReward( Image & canvas, const FeatInfo & feat, const int32_t x, const int32_t y, const bool isDark )
    {
        const Rect area{ x, y, 34, 34 };
        fill( canvas, x, y, area.width, area.height, colorBlack );

        if ( feat.hero ) {
            const int32_t monsterId = getHero( *feat.hero ).monsterIds.front();
            const std::vector<int> frames = AnimationReference( monsterId ).getAnimationVector( Monster_Info::STATIC );
            drawFittedImage( canvas, getCreatureMenuImage( fheroes2::getMonsterData( monsterId ).icnId, frames.empty() ? 0U : static_cast<uint32_t>( frames.front() ) ),
                             { x + 2, y + 2, 30, 30 } );
        }
        else {
            drawSprite( getSmallArtifact( feat.itemId ), canvas, x + 1, y + 1 );
        }

        if ( isDark ) {
            applyTable( canvas, area, getDarkTable( feat.hero ? 4 : 7 ) );
        }
        drawFrame( canvas, area, isDark ? colorStone : colorGold );
    }

    // Slides down from the upper side of the screen between the health and the map.
    void drawGoalBanner( Image & canvas, const FeatInfo & feat, const double openness )
    {
        const std::string title = replaceText( _( "Unlocked: %{name}" ), "%{name}", getRewardName( feat ) );
        const std::string goal = _( feat.goal );

        const int32_t textWidth = std::max( getTextWidth( title, FontType::normalYellow() ), getTextWidth( goal, FontType::smallWhite() ) );
        const int32_t width = textWidth + 34 + 26;
        constexpr int32_t height{ 46 };

        const Rect area{ ( canvas.width() - width ) / 2, static_cast<int32_t>( std::lround( ( openness - 1 ) * ( height + margin ) ) ) + margin, width, height };
        drawPanel( canvas, area, colorGold, 9 );
        drawReward( canvas, feat, area.x + 6, area.y + 6, false );
        drawText( canvas, title, FontType::normalYellow(), area.x + 48, area.y + 7 );
        drawText( canvas, goal, FontType::smallWhite(), area.x + 48, area.y + 27 );
    }
}

struct Hud::Data
{
    explicit Data( const World & world_ )
        : world( world_ )
        , narrator( world_ )
    {
        // Do nothing.
    }

    const World & world;
    HudState state;
    // The warlock who watches all this.
    Narrator narrator;
};

Hud::Hud( World & world )
    : _data( std::make_unique<Data>( world ) )
{
    HudState & hud = _data->state;
    hud.hp = world.hero.hp;
    hud.torch = world.torch;
    hud.lastGold = world.gold;
    hud.lastKeys = world.keys;
    hud.lastCooldown = world.abilityCooldown;
    hud.lastConsumables = world.consumables;

    onNewFloor();
}

Hud::~Hud() = default;

void Hud::onNewFloor()
{
    HudState & hud = _data->state;
    const World & world = _data->world;

    hud.bannerItemId = 0;
    hud.bannerTitle = getThemeName( world.floor.theme );
    hud.bannerText = replaceNumber( replaceNumber( _( "Floor %{floor} of %{count}" ), "%{floor}", world.depth ), "%{count}", floorCount );
    hud.bannerTime = floorBannerTime;
    hud.bannerDuration = floorBannerTime;
    hud.isBannerRed = false;
    hud.bossHp.clear();
}

void Hud::addEvents( const std::vector<Event> & events )
{
    HudState & hud = _data->state;
    const World & world = _data->world;

    _data->narrator.addEvents( events );

    for ( const Event & event : events ) {
        switch ( event.type ) {
        case EventType::MESSAGE:
            if ( event.text.empty() ) {
                break;
            }
            // The same line is not repeated.
            if ( !hud.log.empty() && hud.log.back().text == event.text ) {
                hud.log.back().time = logTime;
                break;
            }
            hud.log.push_back( { event.text, logTime } );
            break;
        case EventType::PICKUP:
            if ( event.itemId > 0 ) {
                const ItemInfo & item = getItem( event.itemId );
                hud.bannerItemId = event.itemId;
                hud.bannerTitle = _( item.name );
                hud.bannerText = getDescription( world, item.id );
                hud.bannerTime = itemBannerTime;
                hud.bannerDuration = itemBannerTime;
                hud.isBannerRed = false;
            }
            break;
        case EventType::ITEM_POWER: {
            const auto iter = std::find_if( hud.itemFlashes.begin(), hud.itemFlashes.end(),
                                            [&event]( const std::pair<int32_t, double> & flash ) { return flash.first == event.itemId; } );
            if ( iter != hud.itemFlashes.end() ) {
                iter->second = flashTime;
            }
            else {
                hud.itemFlashes.emplace_back( event.itemId, flashTime );
            }
            break;
        }
        case EventType::HIT:
            if ( event.actorId == heroId && event.value > 0 ) {
                hud.hurtTime = hurtDuration;
                hud.hpFlash = hurtDuration;
            }
            break;
        case EventType::COMBO:
            hud.comboTime = comboPopTime;
            hud.combo = event.value;
            hud.comboMaxTurns = std::max( world.comboTurns, 1 );
            break;
        case EventType::BOSS_APPEARED:
            hud.bannerItemId = 0;
            hud.bannerTitle = getEnemyName( world, event.actorId );
            if ( hud.bannerTitle.empty() ) {
                hud.bannerTitle = event.text;
            }
            hud.bannerText = _( "Kill it to go deeper!" );
            hud.bannerTime = floorBannerTime;
            hud.bannerDuration = floorBannerTime;
            hud.isBannerRed = true;
            break;
        case EventType::BANNER: {
            const size_t end = event.text.find( '\n' );
            hud.bannerItemId = 0;
            hud.bannerTitle = event.text.substr( 0, end );
            hud.bannerText = end == std::string::npos ? std::string() : event.text.substr( end + 1 );
            hud.bannerTime = floorBannerTime;
            hud.bannerDuration = floorBannerTime;
            hud.isBannerRed = event.flag;
            break;
        }
        case EventType::NEW_FLOOR:
            hud.combo = 0;
            break;
        default:
            break;
        }
    }

    constexpr size_t maxLines{ 5 };
    if ( hud.log.size() > maxLines ) {
        hud.log.erase( hud.log.begin(), hud.log.end() - maxLines );
    }
}

void Hud::announce( const FeatInfo & feat )
{
    HudState & hud = _data->state;
    hud.goals.push_back( &feat );
    if ( hud.goals.size() == 1 ) {
        hud.goalTime = goalBannerTime;
    }

    AudioManager::PlaySound( M82::NWHEROLV );
}

void Hud::drawArt( Frame & frame, const int32_t scale ) const
{
    const HudState & hud = _data->state;
    const World & world = _data->world;

    const int32_t width = ( frame.width + scale - 1 ) / scale;
    const int32_t height = ( frame.height + scale - 1 ) / scale;
    const HudLayout layout = getLayout( world, width, height );

    HudArt art( frame, scale, layout.size, hud.time );

    HudArt::Health health;
    health.hp = std::max( world.hero.hp, 0 );
    health.maxHp = std::max( world.stats.maxHp, 1 );
    health.shield = std::max( world.shield, 0 );
    health.shownHp = hud.hp;
    health.isHurt = hud.hpFlash > 0;
    art.drawHearts( layout.hearts.x, layout.hearts.y, health );

    const double torch = static_cast<double>( world.torch ) / maxTorch;
    const bool isTorchLow = world.torch <= lowTorch;
    art.drawTorch( layout.torch.x, layout.torch.y, torch );
    art.drawGauge( layout.gauge, HudArt::GaugeType::FIRE, hud.torch / maxTorch, hud.torch / maxTorch, isTorchLow && std::fmod( hud.time, 700 ) < 350 );

    art.drawCoin( layout.coin.x, layout.coin.y, hud.goldFlash > flashTime / 2 );
    if ( world.keys > 0 ) {
        art.drawKey( layout.key.x, layout.key.y, hud.keyFlash > flashTime / 2 );
    }

    art.drawFrame( layout.map, HudArt::FrameStyle::GOLD, 215 );

    const bool isAbilityReady = world.abilityCooldown <= 0;
    const double charge = 1 - static_cast<double>( world.abilityCooldown ) / std::max( world.stats.abilityCooldown, 1 );
    art.drawSlot( layout.ability, isAbilityReady ? HudArt::FrameStyle::MAGIC : HudArt::FrameStyle::GOLD, charge );
    art.drawKeyCap( layout.abilityKey );
    for ( size_t i = 0; i < layout.consumables.size(); ++i ) {
        art.drawSlot( layout.consumables[i], world.consumables[i] > 0 ? HudArt::FrameStyle::GOLD : HudArt::FrameStyle::IRON, 0 );
        art.drawKeyCap( layout.consumableKeys[i] );
    }

    int32_t bottom = height - margin;
    for ( const Actor & enemy : world.enemies ) {
        if ( enemy.isBoss && enemy.isAlive() && enemy.isAwake && enemy.kind >= 0 ) {
            const auto shown = hud.bossHp.find( enemy.id );
            const double maxHp = std::max( enemy.maxHp, 1 );
            const double shownHp = shown == hud.bossHp.end() ? 0 : shown->second;
            // It is filled when the boss appears.
            art.drawGauge( getBossGauge( layout, width, bottom ), HudArt::GaugeType::BLOOD, std::min<double>( enemy.hp, shownHp ) / maxHp, shownHp / maxHp, false );
            bottom -= getBossStep( layout.size );
        }
    }
}

void Hud::draw( fheroes2::Image & canvas, const double deltaTime, const Pos & tileUnderCursor )
{
    HudState & hud = _data->state;
    const World & world = _data->world;

    hud.time += deltaTime;

    const int32_t width = canvas.width();
    const int32_t height = canvas.height();

    // ---------------- Red edges
    decrease( hud.hurtTime, deltaTime );
    double edgeStrength = hud.hurtTime / hurtDuration;
    if ( world.hero.isAlive() && ( world.hero.hp <= 2 || world.hero.hp * 5 <= world.stats.maxHp ) ) {
        edgeStrength = std::max( edgeStrength, 0.35 + 0.15 * std::sin( hud.time / 220 ) );
    }
    if ( edgeStrength > 0 ) {
        drawRedEdges( canvas, edgeStrength );
    }

    // ---------------- Health, torch, gold and keys
    approach( hud.torch, world.torch, deltaTime, 200 );
    if ( hud.hp < world.hero.hp ) {
        hud.hp = world.hero.hp;
    }
    else {
        approach( hud.hp, world.hero.hp, deltaTime, 260 );
    }
    decrease( hud.hpFlash, deltaTime );
    decrease( hud.goldFlash, deltaTime );
    decrease( hud.keyFlash, deltaTime );
    decrease( hud.abilityFlash, deltaTime );

    if ( world.gold > hud.lastGold ) {
        hud.goldFlash = flashTime;
    }
    hud.lastGold = world.gold;
    if ( world.keys > hud.lastKeys ) {
        hud.keyFlash = flashTime;
    }
    hud.lastKeys = world.keys;

    const HudLayout layout = getLayout( world, width, height );
    const int32_t size = layout.size;
    const bool isBig = size > 1;

    const FontType numberFont = FontType::normalWhite();
    const int32_t hearts = ( std::max( world.stats.maxHp, 1 ) + 1 ) / 2 + ( std::max( world.shield, 0 ) + 1 ) / 2;
    std::string healthText = std::to_string( std::max( world.hero.hp, 0 ) ) + "/" + std::to_string( world.stats.maxHp );
    if ( world.shield > 0 ) {
        healthText += "+" + std::to_string( world.shield );
    }
    drawOutlinedText( canvas, healthText, isBig ? numberFont : FontType::smallWhite(),
                      layout.hearts.x + ( std::min( hearts, HudArt::heartsInRow ) * 14 + 5 ) * size, layout.hearts.y + ( isBig ? 6 : 2 ) );

    const bool isTorchLow = world.torch <= lowTorch;
    if ( isTorchLow && ( world.torch <= 0 || std::fmod( hud.time, 700 ) < 450 ) ) {
        drawOutlinedText( canvas, world.torch > 0 ? _( "Find fire!" ) : _( "Darkness!" ), isBig ? FontType::normalYellow() : FontType::smallYellow(),
                          layout.gauge.x + layout.gauge.width + 7 * size, layout.gauge.y + ( isBig ? 2 : 1 ) );
    }

    const int32_t numberShift = isBig ? 4 : -2;
    drawOutlinedText( canvas, std::to_string( world.gold ), hud.goldFlash > 0 ? FontType::normalYellow() : numberFont, layout.coin.x + 14 * size,
                      layout.coin.y + numberShift );
    if ( world.keys > 0 ) {
        drawOutlinedText( canvas, std::to_string( world.keys ), hud.keyFlash > 0 ? FontType::normalYellow() : numberFont, layout.key.x + 19 * size,
                          layout.coin.y + numberShift );
    }

    // ---------------- Minimap
    const Rect & mapArea = layout.map;
    const int32_t mapBorder = 4 * size - 3;
    drawMinimap( canvas, world, { mapArea.x + mapBorder, mapArea.y + mapBorder, mapArea.width - 2 * mapBorder, mapArea.height - 2 * mapBorder }, layout.mapScale,
                 hud.time );

    const std::string floorName = replaceNumber( _( "Floor %{floor}" ), "%{floor}", world.depth ) + ". " + getThemeName( world.floor.theme );
    drawOutlinedText( canvas, floorName, FontType::smallWhite(), width - margin - 2, mapArea.y + mapArea.height + 3, Align::RIGHT );

    const std::string floorEvent = getFloorEventText( world );
    if ( !floorEvent.empty() ) {
        const bool isUrgent = world.floor.event == FloorEvent::FLOOD ? world.floor.eventTurns <= 2 : ( world.floor.eventTurns > 0 && world.floor.eventTurns <= 30 );
        drawOutlinedText( canvas, floorEvent, isUrgent ? FontType::normalYellow() : FontType::normalWhite(), mapArea.x - 8, margin + 3, Align::RIGHT );
    }

    // ---------------- Artifacts
    const int32_t itemsTop = mapArea.y + mapArea.height + 17;
    const int32_t itemsHeight = height - margin - itemsTop;
    const int32_t columnStep = 34;
    // Many items cover each other a bit instead of covering the floor.
    const int32_t itemRows = std::max( static_cast<int32_t>( world.items.size() + 1 ) / 2, 1 );
    const int32_t itemStep = std::clamp( itemsHeight / itemRows, 14, 34 );
    const int32_t itemsInColumn = std::max( itemsHeight / itemStep, 1 );
    Info info;

    const Point cursor = getCanvasCursor();
    if ( cursor != hud.cursor ) {
        hud.cursor = cursor;
        hud.cursorTime = 0;
    }
    hud.cursorTime += deltaTime;
    // The cursor of those who play with a keyboard lies somewhere and must not disturb them.
    const bool isCursorUsed = hud.cursorTime < 4000;

    for ( size_t i = 0; i < world.items.size(); ++i ) {
        const int32_t itemId = world.items[i].itemId;
        const int32_t column = static_cast<int32_t>( i ) / itemsInColumn;
        const int32_t row = static_cast<int32_t>( i ) % itemsInColumn;
        const Rect area{ width - margin - 32 - column * columnStep, itemsTop + row * itemStep, 32, 32 };

        const auto flash
            = std::find_if( hud.itemFlashes.begin(), hud.itemFlashes.end(), [itemId]( const std::pair<int32_t, double> & value ) { return value.first == itemId; } );
        const double flashValue = flash == hud.itemFlashes.end() ? 0 : flash->second;
        // The item jumps out of its place.
        const int32_t shift = static_cast<int32_t>( 6 * flashValue / flashTime );

        drawSprite( getSmallArtifact( itemId ), canvas, area.x - shift, area.y );
        drawFrame( canvas, { area.x - shift, area.y, area.width, area.height }, colorBlack );
        drawFrame( canvas, { area.x - shift + 1, area.y + 1, area.width - 2, area.height - 2 }, flashValue > 0 ? colorWhite : colorGoldDark );
        if ( flashValue > flashTime / 2 ) {
            applyTable( canvas, { area.x - shift, area.y, area.width, area.height }, getWhiteTable() );
        }

        if ( isCursorUsed && ( area & cursor ) ) {
            const ItemInfo & item = getItem( itemId );
            info.image = &getBigArtifact( itemId );
            info.title = _( item.name );
            info.text = getDescription( world, item.id );
        }
    }

    for ( std::pair<int32_t, double> & flash : hud.itemFlashes ) {
        flash.second -= deltaTime;
    }
    hud.itemFlashes.erase( std::remove_if( hud.itemFlashes.begin(), hud.itemFlashes.end(), []( const std::pair<int32_t, double> & flash ) { return flash.second <= 0; } ),
                           hud.itemFlashes.end() );

    // ---------------- Ability and consumables
    const HeroInfo & hero = getHero( world.heroType );
    const int32_t slotTop = layout.ability.y;

    if ( world.abilityCooldown == 0 && hud.lastCooldown > 0 ) {
        hud.abilityFlash = 160;
    }
    hud.lastCooldown = world.abilityCooldown;

    const Rect & abilityArea = layout.ability;
    const bool isAbilityReady = world.abilityCooldown <= 0;
    drawSlotPicture( canvas, abilityArea, getAbilityImage( world.heroType ), isAbilityReady, hud.abilityFlash );
    if ( !isAbilityReady ) {
        const Image number = scaleImage( makeTextImage( std::to_string( world.abilityCooldown ), FontType::normalWhite() ), isBig ? 2 : 1.5 );
        drawOutlinedImage( number, canvas, abilityArea.x + ( abilityArea.width - number.width() ) / 2 + 2,
                           abilityArea.y + ( abilityArea.height - number.height() ) / 2 - ( isBig ? 4 : 2 ) );
    }
    drawKeyText( canvas, _( "Space" ), layout.abilityKey, size );
    if ( isCursorUsed && ( abilityArea & cursor ) ) {
        info.image = &getAbilityImage( world.heroType );
        info.title = _( hero.abilityName );
        info.text = _( hero.abilityDescription );
    }

    for ( int32_t i = 0; i < static_cast<int32_t>( world.consumables.size() ); ++i ) {
        const size_t index = static_cast<size_t>( i );
        const int32_t count = world.consumables[index];
        if ( count > hud.lastConsumables[index] ) {
            hud.consumableFlashes[index] = 160;
        }
        hud.lastConsumables[index] = count;
        decrease( hud.consumableFlashes[index], deltaTime );

        const Rect & area = layout.consumables[index];
        drawSlotPicture( canvas, area, getConsumableImage( i ), count > 0, hud.consumableFlashes[index] );
        if ( count > 0 ) {
            drawOutlinedText( canvas, std::to_string( count ), FontType::normalWhite(), area.x + area.width - 4 * size, area.y + 3 * size, Align::RIGHT );
        }
        drawKeyText( canvas, std::to_string( i + 1 ), layout.consumableKeys[index], size );

        if ( isCursorUsed && ( area & cursor ) ) {
            info.image = &getConsumableImage( i );
            info.title = getConsumableName( i );
            info.text = getConsumableDescription( i );
        }
    }

    // ---------------- Log
    const int32_t logWidth = std::max( ( width - getInfoWidth( canvas ) ) / 2 - margin - 8, 166 );
    const FontType logFont = getTextFont( canvas );
    const int32_t logLineHeight = getLineHeight( logFont );
    int32_t logBottom = slotTop - 6;
    for ( auto line = hud.log.rbegin(); line != hud.log.rend(); ++line ) {
        line->time -= deltaTime;
        if ( line->time <= 0 ) {
            continue;
        }

        const std::vector<std::string> parts = splitText( line->text, logFont, logWidth );
        logBottom -= static_cast<int32_t>( parts.size() ) * logLineHeight + 2;
        if ( logBottom < layout.statusBottom + 70 ) {
            break;
        }

        const uint8_t alpha = static_cast<uint8_t>( std::clamp( line->time * 255 / logFadeTime, 0.0, 255.0 ) );
        for ( size_t i = 0; i < parts.size(); ++i ) {
            const int32_t y = logBottom + static_cast<int32_t>( i ) * logLineHeight;
            fheroes2::AlphaBlit( makeOutlinedTextImage( parts[i], logFont ), canvas, margin, y - 2, alpha );
        }
    }
    hud.log.erase( std::remove_if( hud.log.begin(), hud.log.end(), []( const LogLine & line ) { return line.time <= 0; } ), hud.log.end() );

    // ---------------- Combo
    decrease( hud.comboTime, deltaTime );
    hud.combo = world.combo;
    // The banner is shown at the same place.
    if ( world.combo >= 2 && hud.bannerTime <= 0 ) {
        const double pop = hud.comboTime / comboPopTime;
        const double scale = ( hud.combo >= 10 ? 2.0 : ( hud.combo >= 5 ? 1.6 : 1.2 ) ) + pop * 0.9;
        const Image number = scaleImage( makeTextImage( "x" + std::to_string( hud.combo ), hud.combo >= 5 ? largeGold() : largeSilver() ), scale );

        int32_t x = margin + 60 - number.width() / 2;
        int32_t y = layout.statusBottom + 32 - number.height() / 2;
        if ( hud.combo >= 5 || pop > 0 ) {
            const int32_t shake = std::min( 1 + hud.combo / 6 + static_cast<int32_t>( pop * 3 ), 5 );
            x += static_cast<int32_t>( getNoise() % static_cast<uint32_t>( 2 * shake + 1 ) ) - shake;
            y += static_cast<int32_t>( getNoise() % static_cast<uint32_t>( 2 * shake + 1 ) ) - shake;
        }
        drawOutlinedImage( number, canvas, std::max( x, 2 ), y );

        const int32_t barY = layout.statusBottom + 52;
        const int32_t comboWidth = 80;
        const int32_t turnsWidth = std::clamp( world.comboTurns * ( comboWidth - 2 ) / std::max( hud.comboMaxTurns, 1 ), 0, comboWidth - 2 );
        fill( canvas, margin + 20, barY, comboWidth, 5, colorBlack );
        fill( canvas, margin + 21, barY + 1, turnsWidth, 3, hud.combo >= 5 ? 204 : 14 );
        drawOutlinedText( canvas, hud.combo >= 5 ? _( "RAMPAGE!" ) : _( "combo" ), hud.combo >= 5 ? FontType::smallYellow() : FontType::smallWhite(), margin + 60,
                          barY + 7, Align::CENTER );
    }

    // ---------------- Bosses
    int32_t bottom = height - margin;
    for ( const Actor & enemy : world.enemies ) {
        if ( enemy.isBoss && enemy.isAlive() && enemy.isAwake && enemy.kind >= 0 ) {
            drawBossText( canvas, hud, enemy, bottom, layout, deltaTime );
            bottom -= getBossStep( size );
        }
    }

    // ---------------- Description
    if ( info.isEmpty() && isCursorUsed ) {
        info = getTileInfo( world, tileUnderCursor );
    }
    if ( info.isEmpty() ) {
        info = getNeighbourInfo( world );
    }
    if ( !info.isEmpty() ) {
        drawInfo( canvas, world, info, bottom );
    }

    // ---------------- The voice of the warlock
    // It is between the health and the map. Two texts at the same time are too much.
    const FontType warningFont = isBig ? FontType::normalWhite() : FontType::smallWhite();
    const int32_t voiceX = std::max( layout.hearts.x + ( std::min( hearts, HudArt::heartsInRow ) * 14 + 5 ) * size + getTextWidth( healthText, warningFont ),
                                     layout.gauge.x + layout.gauge.width + 7 * size + getTextWidth( _( "Find fire!" ), warningFont ) )
                           + 10 * size;
    const int32_t voiceRight = mapArea.x - 8 - ( floorEvent.empty() ? 0 : getTextWidth( floorEvent, FontType::normalYellow() ) + 10 );
    _data->narrator.draw( canvas, { voiceX, margin, voiceRight - voiceX, 60 }, deltaTime, hud.bannerTime > 0 || !hud.goals.empty() );

    // ---------------- Goals
    decrease( hud.goalTime, deltaTime );
    if ( hud.goalTime <= 0 && !hud.goals.empty() ) {
        hud.goals.erase( hud.goals.begin() );
        hud.goalTime = hud.goals.empty() ? 0 : goalBannerTime;
    }
    if ( !hud.goals.empty() ) {
        const double openness = std::min( { ( goalBannerTime - hud.goalTime ) / goalSlideTime, hud.goalTime / goalSlideTime, 1.0 } );
        drawGoalBanner( canvas, *hud.goals.front(), openness );
    }

    // ---------------- Banner
    decrease( hud.bannerTime, deltaTime );
    if ( hud.bannerTime <= 0 ) {
        hud.bannerItemId = 0;
        return;
    }

    const double openness = getRibbonOpenness( hud.bannerTime, hud.bannerDuration );
    const bool isItem = hud.bannerItemId > 0;
    const int32_t ribbonHeight = isItem ? 96 : 66;
    // Below the map and the name of the floor.
    const int32_t centerY = std::max( height / 4, std::max( layout.statusBottom, mapArea.y + mapArea.height + 14 ) + ribbonHeight / 2 + 4 );
    drawRibbon( canvas, centerY, ribbonHeight, openness, hud.isBannerRed ? colorRed : colorGold );
    if ( openness < 1 ) {
        return;
    }

    if ( !isItem ) {
        const Image title = makeTextImage( hud.bannerTitle, hud.isBannerRed ? largeSilver() : largeGold() );
        drawSprite( title, canvas, ( width - title.width() ) / 2, centerY - 26 );
        drawText( canvas, hud.bannerText, FontType::normalWhite(), width / 2, centerY + 9, Align::CENTER );
        return;
    }

    const Image & picture = getBigArtifact( hud.bannerItemId );
    const Image title = makeTextImage( hud.bannerTitle, largeGold() );
    const int32_t textWidth
        = std::min( std::max( title.width(), getTextWidth( hud.bannerText, FontType::normalWhite() ) ), width - 2 * getRibbonFade( width ) - picture.width() - 16 );
    const int32_t totalWidth = picture.width() + 16 + textWidth;
    const int32_t x = ( width - totalWidth ) / 2;
    drawSprite( picture, canvas, x, centerY - picture.height() / 2 );

    const int32_t textX = x + picture.width() + 16;
    const int32_t textHeight = 32 + drawWrappedText( nullptr, hud.bannerText, FontType::normalWhite(), 0, 0, textWidth );
    drawSprite( title, canvas, textX, centerY - textHeight / 2 );
    drawWrappedText( &canvas, hud.bannerText, FontType::normalWhite(), textX, centerY - textHeight / 2 + 34, textWidth );
}

// ---------------------------------------------------------------- Menus

namespace
{
    using fheroes2::Key;

    // Events of a single frame of a menu.
    class MenuLoop
    {
    public:
        MenuLoop()
        {
            // Forget the click or the key that opened this menu.
            LocalEvent::Get().reset();
            _cursor = getCanvasCursor();
        }

        // Waits for the next frame. Returns false if the application is going to be closed.
        bool next()
        {
            LocalEvent & le = LocalEvent::Get();

            _key = Key::NONE;
            _isClicked = false;
            _wheel = 0;

            const Point oldCursor = _cursor;

            while ( true ) {
                // The frame rate is limited here, so there is no need to wait inside of this call.
                if ( !le.HandleEvents( false, true ) ) {
                    return false;
                }

                if ( le.isAnyKeyPressed() ) {
                    _key = le.getPressedKeyValue();
                }
                if ( le.MouseClickLeft() ) {
                    _isClicked = true;
                }
                if ( le.isMouseWheelUp() ) {
                    --_wheel;
                }
                else if ( le.isMouseWheelDown() ) {
                    ++_wheel;
                }

                if ( _key != Key::NONE || _isClicked || _wheel != 0 || _timer.getMs() >= 16 ) {
                    break;
                }

                fheroes2::delayforMs( 1 );
            }

            _cursor = getCanvasCursor();
            _isMouseMoved = _cursor != oldCursor;

            _deltaTime = std::min( _timer.getS() * 1000, 100.0 );
            _timer.reset();
            _time += _deltaTime;

            return true;
        }

        bool isPressed( const std::initializer_list<Key> & keys ) const
        {
            return _key != Key::NONE && std::find( keys.begin(), keys.end(), _key ) != keys.end();
        }

        bool isClicked( const Rect & area ) const
        {
            return _isClicked && ( area & _cursor );
        }

        bool isHovered( const Rect & area ) const
        {
            return area & _cursor;
        }

        bool isMouseMoved() const
        {
            return _isMouseMoved;
        }

        int32_t getWheel() const
        {
            return _wheel;
        }

        const Point & getCursor() const
        {
            return _cursor;
        }

        // In milliseconds.
        double getDeltaTime() const
        {
            return _deltaTime;
        }

        double getTime() const
        {
            return _time;
        }

    private:
        fheroes2::Time _timer;
        Key _key{ Key::NONE };
        Point _cursor;
        bool _isClicked{ false };
        bool _isMouseMoved{ false };
        int32_t _wheel{ 0 };
        double _deltaTime{ 0 };
        double _time{ 0 };
    };

    struct Button
    {
        Rect area;
        std::string name;
        std::string key;
    };

    void drawButton( Image & canvas, const Button & button, const bool isSelected )
    {
        const Rect & area = button.area;
        drawStone( canvas, area, isSelected ? 2 : 7 );
        drawFrame( canvas, area, colorBlack );
        drawFrame( canvas, { area.x + 1, area.y + 1, area.width - 2, area.height - 2 }, isSelected ? colorGoldBright : colorGoldDark );
        if ( isSelected ) {
            drawFrame( canvas, { area.x + 2, area.y + 2, area.width - 4, area.height - 4 }, colorGold );
        }

        const FontType font = isSelected ? FontType::normalYellow() : FontType::normalWhite();
        const int32_t keyWidth = button.key.empty() ? 0 : getTextWidth( button.key, FontType::smallWhite() ) + 14;
        const int32_t nameWidth = getTextWidth( button.name, font );
        const int32_t x = area.x + ( area.width - keyWidth - nameWidth ) / 2;
        drawText( canvas, button.name, font, x, area.y + ( area.height - 15 ) / 2 );
        if ( keyWidth > 0 ) {
            drawKeyName( canvas, button.key, x + nameWidth + 6 + ( keyWidth - 6 ) / 2, area.y + ( area.height - 13 ) / 2 );
        }
    }

    // Buttons in one line in the middle of the canvas.
    std::vector<Button> makeButtons( const Image & canvas, const int32_t y, const std::vector<std::pair<std::string, std::string>> & names )
    {
        const int32_t count = static_cast<int32_t>( names.size() );
        const int32_t gap = 10;
        const int32_t width = std::min( 180, ( canvas.width() - 20 - ( count - 1 ) * gap ) / std::max( count, 1 ) );
        int32_t x = ( canvas.width() - width * count - gap * ( count - 1 ) ) / 2;

        std::vector<Button> buttons;
        for ( const std::pair<std::string, std::string> & name : names ) {
            buttons.push_back( { { x, y, width, 28 }, name.first, name.second } );
            x += width + gap;
        }

        return buttons;
    }

    // Volume and full screen mode. It takes the upper corners of the canvas.
    class SettingsBar
    {
    public:
        explicit SettingsBar( const Image & canvas )
            : _music( makeVolumeArea( 10, _( "Music" ) ) )
            , _sound( makeVolumeArea( _music.x + _music.width + 12, _( "Sound" ) ) )
        {
            const int32_t width = keyWidth + getTextWidth( _( "Full screen" ), FontType::smallWhite() );
            _screen = { canvas.width() - 10 - width, _music.y, width, _music.height };

            const int32_t voiceWidth
                = keyWidth + std::max( getTextWidth( _( "Warlock talks" ), FontType::smallWhite() ), getTextWidth( _( "Warlock is silent" ), FontType::smallWhite() ) );
            _voice = { _screen.x - 14 - voiceWidth, _music.y, voiceWidth, _music.height };
        }

        // Returns true if the full screen mode has to be switched. Positions on the canvas are not valid after this.
        bool update( const MenuLoop & loop )
        {
            Settings & conf = Settings::Get();

            int32_t music = conf.MusicVolume();
            if ( loop.isPressed( { Key::KEY_M } ) ) {
                music = ( music + 1 ) % ( maxVolume + 1 );
            }
            else if ( loop.isClicked( _music ) ) {
                music = getClickedVolume( _music, loop.getCursor().x, music );
            }
            if ( music != conf.MusicVolume() ) {
                conf.SetMusicVolume( music );
                Music::setVolume( 100 * conf.MusicVolume() / maxVolume );
                conf.Save( Settings::configFileName );
            }

            int32_t sound = conf.SoundVolume();
            if ( loop.isPressed( { Key::KEY_N } ) ) {
                sound = ( sound + 1 ) % ( maxVolume + 1 );
            }
            else if ( loop.isClicked( _sound ) ) {
                sound = getClickedVolume( _sound, loop.getCursor().x, sound );
            }
            if ( sound != conf.SoundVolume() ) {
                conf.SetSoundVolume( sound );
                Mixer::setVolume( 100 * conf.SoundVolume() / maxVolume );
                conf.Save( Settings::configFileName );
                AudioManager::PlaySound( M82::EXPERNCE );
            }

            if ( loop.isPressed( { Key::KEY_V } ) || loop.isClicked( _voice ) ) {
                getRecords().isWarlockSilent = !getRecords().isWarlockSilent;
                saveRecords();
            }

            return loop.isPressed( { Key::KEY_F4, Key::KEY_F } ) || loop.isClicked( _screen );
        }

        void draw( Image & canvas, const MenuLoop & loop ) const
        {
            const Settings & conf = Settings::Get();

            drawVolume( canvas, _music, "M", _( "Music" ), conf.MusicVolume(), loop.isHovered( _music ) );
            drawVolume( canvas, _sound, "N", _( "Sound" ), conf.SoundVolume(), loop.isHovered( _sound ) );

            drawKeyName( canvas, "V", _voice.x + 7, _voice.y );
            drawText( canvas, getRecords().isWarlockSilent ? _( "Warlock is silent" ) : _( "Warlock talks" ),
                      loop.isHovered( _voice ) ? FontType::smallYellow() : FontType::smallWhite(), _voice.x + keyWidth, _voice.y + 2 );

            drawKeyName( canvas, "F", _screen.x + 7, _screen.y );
            drawText( canvas, _( "Full screen" ), loop.isHovered( _screen ) ? FontType::smallYellow() : FontType::smallWhite(), _screen.x + keyWidth, _screen.y + 2 );
        }

    private:
        static constexpr int32_t maxVolume{ 10 };
        static constexpr int32_t keyWidth{ 18 };
        static constexpr int32_t stepWidth{ 4 };

        Rect _music;
        Rect _sound;
        Rect _screen;
        // The comments of the warlock during runs.
        Rect _voice;

        static Rect makeVolumeArea( const int32_t x, const std::string & name )
        {
            return { x, 12, keyWidth + getTextWidth( name, FontType::smallWhite() ) + 5 + maxVolume * stepWidth, 13 };
        }

        static int32_t getClickedVolume( const Rect & area, const int32_t x, const int32_t current )
        {
            const int32_t barX = area.x + area.width - maxVolume * stepWidth;
            if ( x < barX ) {
                // This is the name: silence or the default volume.
                return current > 0 ? 0 : 6;
            }

            return std::clamp( ( x - barX ) / stepWidth + 1, 1, maxVolume );
        }

        static void drawVolume( Image & canvas, const Rect & area, const std::string & key, const std::string & name, const int32_t volume, const bool isHovered )
        {
            drawKeyName( canvas, key, area.x + 7, area.y );
            drawText( canvas, name, isHovered ? FontType::smallYellow() : FontType::smallWhite(), area.x + keyWidth, area.y + 2 );

            for ( int32_t i = 0; i < maxVolume; ++i ) {
                const int32_t height = 3 + i * 8 / maxVolume;
                fill( canvas, area.x + area.width - ( maxVolume - i ) * stepWidth, area.y + 12 - height, stepWidth - 1, height, i < volume ? colorGold : colorBlack );
            }
        }
    };

    // A stone wall with the light of torches on it.
    class Background
    {
    public:
        // Torches are given with their positions and radius of light.
        Background( const Image & canvas, std::vector<std::pair<Point, int32_t>> torches, const int32_t fireScale )
            : _torches( std::move( torches ) )
            , _fireScale( fireScale )
        {
            const int32_t width = canvas.width();
            const int32_t height = canvas.height();

            _wall._disableTransformLayer();
            _wall.resize( width, height );
            const Image & stone = Assets::getImage( ICN::STONEBAK_EVIL, 0 );
            for ( int32_t y = 0; y < height; y += stone.height() ) {
                for ( int32_t x = 0; x < width; x += stone.width() ) {
                    fheroes2::Copy( stone, 0, 0, _wall, x, y, stone.width(), stone.height() );
                }
            }

            _light.resize( static_cast<size_t>( width ) * static_cast<size_t>( height ) );
            for ( int32_t y = 0; y < height; ++y ) {
                for ( int32_t x = 0; x < width; ++x ) {
                    double light = 0;
                    for ( const std::pair<Point, int32_t> & torch : _torches ) {
                        const double distance = std::hypot( x - torch.first.x, y - torch.first.y ) / torch.second;
                        light += std::max( 0.0, 1 - distance );
                    }
                    _light[static_cast<size_t>( y * width + x )] = static_cast<uint8_t>( std::min( light, 1.0 ) * 200 );
                }
            }
        }

        void draw( Image & canvas, const double deltaTime )
        {
            _time += deltaTime;
            _flicker += ( static_cast<double>( getNoise() % 1000 ) / 1000 - _flicker ) * std::min( deltaTime / 160, 1.0 );
            const int32_t strength = 235 + static_cast<int32_t>( _flicker * 50 );

            const int32_t width = std::min( canvas.width(), _wall.width() );
            const int32_t height = std::min( canvas.height(), _wall.height() );

            for ( int32_t y = 0; y < height; ++y ) {
                const uint8_t * in = _wall.image() + static_cast<ptrdiff_t>( y ) * _wall.width();
                const uint8_t * light = _light.data() + static_cast<ptrdiff_t>( y ) * _wall.width();
                uint8_t * out = canvas.image() + static_cast<ptrdiff_t>( y ) * canvas.width();

                for ( int32_t x = 0; x < width; ++x ) {
                    const int32_t value = light[x] * strength / 256;
                    const int32_t level = darkLevels - 1 - ( value * 16 * ( darkLevels - 1 ) / 200 + getDither( x, y ) - 8 ) / 16;
                    out[x] = getDarkTable( level )[in[x]];
                }
            }

            const int32_t s = _fireScale;
            for ( const std::pair<Point, int32_t> & torch : _torches ) {
                const Point & pos = torch.first;
                fill( canvas, pos.x - 4 * s, pos.y, 9 * s, 6 * s, colorBlack );
                fill( canvas, pos.x - 3 * s, pos.y + s, 7 * s, 4 * s, 26 );
                fill( canvas, pos.x - 3 * s, pos.y + s, 7 * s, s, 18 );
                fill( canvas, pos.x - 3 * s, pos.y + 4 * s, 7 * s, s, 31 );
                fill( canvas, pos.x - 2 * s, pos.y + 6 * s, 5 * s, 25 * s, colorBlack );
                fill( canvas, pos.x - s, pos.y + 6 * s, 3 * s, 24 * s, 54 );
                fill( canvas, pos.x - s, pos.y + 6 * s, s, 24 * s, 50 );
                fill( canvas, pos.x - 3 * s, pos.y + 14 * s, 7 * s, 4 * s, colorBlack );
                fill( canvas, pos.x - 2 * s, pos.y + 15 * s, 5 * s, 2 * s, 22 );
                drawFlame( canvas, pos.x, pos.y, 19 * s, 34 * s, _time, 1 );
            }
        }

    private:
        Image _wall;
        std::vector<uint8_t> _light;
        std::vector<std::pair<Point, int32_t>> _torches;
        int32_t _fireScale;
        double _flicker{ 0.5 };
        double _time{ 0 };
    };

    // The position is the middle of the feet.
    void drawCreature( Image & canvas, const int icnId, const int32_t frame, const Point & feet, const int32_t scale, const ColorTable * table = nullptr,
                       const bool isFlipped = false )
    {
        const fheroes2::Sprite & sprite = getCreatureMenuImage( icnId, static_cast<uint32_t>( std::max( frame, 0 ) ) );
        if ( sprite.empty() ) {
            return;
        }

        const int32_t offsetX = isFlipped ? -sprite.x() - sprite.width() : sprite.x();
        const Point position{ feet.x + offsetX * scale, feet.y + sprite.y() * scale };
        if ( scale == 1 && table == nullptr ) {
            fheroes2::Blit( sprite, canvas, position.x, position.y, isFlipped );
            return;
        }

        Image image = scale == 1 ? Image( sprite ) : scaleImage( sprite, scale );
        if ( table != nullptr ) {
            fheroes2::ApplyPalette( image, std::vector<uint8_t>( table->begin(), table->end() ) );
        }
        fheroes2::Blit( image, canvas, position.x, position.y, isFlipped );
    }

    // The horizontal distance from the feet of the creature to the middle of its body.
    int32_t getBodyCenter( const int icnId, const int32_t frame )
    {
        const fheroes2::Sprite & sprite = getCreatureMenuImage( icnId, static_cast<uint32_t>( std::max( frame, 0 ) ) );
        const Rect body = fheroes2::GetActiveROI( sprite );
        return sprite.x() + body.x + body.width / 2;
    }

    int32_t getStandingFrame( const int32_t monsterId )
    {
        const AnimationReference reference( monsterId );
        const std::vector<int> & frames = reference.getAnimationVector( Monster_Info::STATIC );
        return frames.empty() ? 0 : frames.front();
    }

    // Returns nullptr if it was not a creature.
    const EnemyInfo * getKiller( const World & world )
    {
        const std::vector<EnemyInfo> & enemies = getEnemies();
        const auto iter = std::find_if( enemies.begin(), enemies.end(), [&world]( const EnemyInfo & enemy ) { return world.run.killer == _( enemy.name ); } );
        return iter != enemies.end() ? &*iter : nullptr;
    }

    int getMonsterIcn( const int32_t monsterId )
    {
        return fheroes2::getMonsterData( monsterId ).icnId;
    }

    // The last choice of the player.
    StartChoice lastChoice{ StartType::NEW_RUN, HeroType::PIKEMAN };

    // One of the choices on the first screen.
    struct Card
    {
        StartType type{ StartType::NEW_RUN };
        HeroType heroType{ HeroType::PIKEMAN };
        int32_t monsterId{ 0 };
        std::string name;
        // The goal that has to be reached before this choice is possible or nullptr.
        const FeatInfo * lock{ nullptr };
        Rect area;
    };

    // Everything has the same color.
    const ColorTable & getSilhouetteTable()
    {
        static const ColorTable table = []() {
            ColorTable result;
            result.fill( 33 );
            return result;
        }();
        return table;
    }

    void drawCard( Image & canvas, const Card & card, const bool isSelected, const bool isSmallFont )
    {
        const Rect & area = card.area;
        drawPanel( canvas, area, isSelected ? colorGoldBright : colorStone, isSelected ? 6 : 11 );
        if ( isSelected ) {
            drawFrame( canvas, { area.x + 2, area.y + 2, area.width - 4, area.height - 4 }, colorGold );
        }

        const int icnId = getMonsterIcn( card.monsterId );
        const int32_t frame = getStandingFrame( card.monsterId );
        const fheroes2::Sprite & sprite = getCreatureMenuImage( icnId, static_cast<uint32_t>( frame ) );
        const Rect place{ area.x + 5, area.y + 5, area.width - 10, area.height - 31 };

        const ColorTable * table = isSelected ? nullptr : &getDarkTable( 5 );
        if ( card.lock != nullptr ) {
            table = &getSilhouetteTable();
        }

        if ( sprite.width() <= place.width && sprite.height() <= place.height ) {
            drawCreature( canvas, icnId, frame, { area.x + area.width / 2 - getBodyCenter( icnId, frame ), area.y + area.height - 26 }, 1, table );
        }
        else {
            // It is too big for this card.
            Image image = sprite;
            if ( table != nullptr ) {
                fheroes2::ApplyPalette( image, std::vector<uint8_t>( table->begin(), table->end() ) );
            }
            drawFittedImage( canvas, image, place );
        }

        if ( card.lock != nullptr ) {
            drawPadlock( canvas, area.x + area.width / 2 - 6, area.y + area.height / 2 - 10 );
        }

        fheroes2::Text name( card.name, { isSmallFont ? FontSize::SMALL : FontSize::NORMAL, isSelected ? FontColor::YELLOW : FontColor::WHITE } );
        name.fitToOneRow( area.width - 6 );
        name.draw( area.x + ( area.width - name.width() ) / 2, area.y + area.height - ( isSmallFont ? 17 : 20 ), canvas );
    }

    // These functions return the height of what they draw and only measure it if there is no image.
    int32_t drawRecord( Image * image, const HeroRecord & record, const FontType font, const int32_t x, const int32_t y, const int32_t width )
    {
        std::vector<std::pair<const char *, int32_t>> values{ { _( "Best floor" ), record.bestFloor },
                                                              { _( "Most kills" ), record.mostKills },
                                                              { _( "Wins" ), record.wins } };
        if ( record.wins > 0 ) {
            values.emplace_back( _( "Fastest win" ), record.fastestWin );
        }

        // Two columns.
        const int32_t columnWidth = ( width - 16 ) / 2;
        const int32_t lineHeight = getLineHeight( font ) + 2;
        for ( size_t i = 0; i < values.size() && image != nullptr; ++i ) {
            const int32_t left = x + static_cast<int32_t>( i % 2 ) * ( columnWidth + 16 );
            const int32_t top = y + static_cast<int32_t>( i / 2 ) * lineHeight;
            drawText( *image, values[i].first, font, left, top );
            drawText( *image, std::to_string( values[i].second ), { font.size, FontColor::YELLOW }, left + columnWidth, top, Align::RIGHT );
        }

        return static_cast<int32_t>( values.size() + 1 ) / 2 * lineHeight;
    }

    int32_t drawHeroDescription( Image * image, const HeroInfo & hero, const FeatInfo * lock, const FontType font, const int32_t areaX, const int32_t areaY,
                                 const int32_t areaWidth )
    {
        const int32_t x = areaX + 12;
        const int32_t width = areaWidth - 24;
        int32_t y = areaY + 8;

        if ( image != nullptr ) {
            drawSprite( makeTextImage( _( hero.name ), largeGold() ), *image, x - 2, y );
            drawHeart( *image, x + width - 36, y + 8 );
            drawText( *image, std::to_string( hero.stats.maxHp ), FontType::normalWhite(), x + width, y + 6, Align::RIGHT );
        }
        y += 36;

        // What the warlock thinks about it.
        y += drawWrappedText( image, getServantRemark( hero.type ), { font.size, FontColor::YELLOW }, x, y, width ) + 8;

        if ( lock != nullptr ) {
            if ( image != nullptr ) {
                drawPadlock( *image, x, y + 2 );
            }
            y += std::max( drawWrappedText( image, replaceText( _( "To unlock: %{goal}" ), "%{goal}", _( lock->goal ) ), FontType::normalYellow(), x + 20, y,
                                            width - 20 ),
                           18 )
                 + 8;
        }

        y += drawWrappedText( image, _( hero.attackDescription ), font, x, y, width ) + 12;

        if ( image != nullptr ) {
            fill( *image, x, y, width, 1, colorGoldDark );
            drawText( *image, _( hero.abilityName ), FontType::normalYellow(), x, y + 8 );
            drawKeyName( *image, _( "Space" ), x + width - 20, y + 9 );
        }
        y += 28;
        y += drawWrappedText( image, _( hero.abilityDescription ), font, x, y, width ) + 10;

        std::string evolution;
        for ( size_t i = 1; i < hero.monsterIds.size(); ++i ) {
            evolution += i == 1 ? "" : ", ";
            evolution += Monster( hero.monsterIds[i] ).GetName();
        }
        if ( !evolution.empty() ) {
            evolution = replaceText( _( "Grows after every boss: %{names}." ), "%{names}", evolution );
            y += drawWrappedText( image, evolution, { font.size, FontColor::YELLOW }, x, y, width ) + 10;
        }

        const HeroRecord & record = getRecords().getHero( hero.type );
        if ( record.runs > 0 ) {
            if ( image != nullptr ) {
                fill( *image, x, y, width, 1, colorGoldDark );
            }
            y += 8;
            y += drawRecord( image, record, font, x, y, width ) + 8;
        }

        return y - areaY;
    }

    std::string getDailyName( const int32_t date )
    {
        const auto getTwoDigits = []( const int32_t number ) { return ( number < 10 ? "0" : "" ) + std::to_string( number ); };
        return replaceText( _( "Daily run %{date}" ), "%{date}",
                            std::to_string( date / 10000 ) + "-" + getTwoDigits( date / 100 % 100 ) + "-" + getTwoDigits( date % 100 ) );
    }

    int32_t drawDailyDescription( Image * image, const RunSetup & setup, const FontType font, const int32_t areaX, const int32_t areaY, const int32_t areaWidth )
    {
        const HeroInfo & hero = getHero( setup.heroType );
        const FontType yellowFont{ font.size, FontColor::YELLOW };

        const int32_t x = areaX + 12;
        const int32_t width = areaWidth - 24;
        int32_t y = areaY + 8;

        if ( image != nullptr ) {
            drawSprite( makeTextImage( _( hero.name ), largeGold() ), *image, x - 2, y );
        }
        y += 36;
        y += drawWrappedText( image, getDailyName( setup.date ), FontType::normalYellow(), x, y, width ) + 6;
        y += drawWrappedText( image, _( "Today every warlock sends the same creature into the same dungeon. All artifacts are unlocked. Only the first try counts." ), font, x,
                              y, width )
             + 10;

        if ( image != nullptr ) {
            fill( *image, x, y, width, 1, colorGoldDark );
        }
        y += 8;
        y += drawWrappedText( image, _( hero.attackDescription ), font, x, y, width ) + 5;
        y += drawWrappedText( image, std::string( _( hero.abilityName ) ) + ": " + _( hero.abilityDescription ), font, x, y, width ) + 10;

        const DailyRecord & record = getRecords().daily;
        if ( record.date == setup.date ) {
            std::string result = record.isVictory ? _( "Your result: victory in %{turns} turns, %{kills} kills." ) : _( "Your result: floor %{floor}, %{kills} kills." );
            result = replaceNumber( replaceNumber( replaceNumber( result, "%{turns}", record.turns ), "%{floor}", record.floor ), "%{kills}", record.kills );

            if ( image != nullptr ) {
                fill( *image, x, y, width, 1, colorGoldDark );
            }
            y += 8;
            y += drawWrappedText( image, result, yellowFont, x, y, width ) + 10;
        }

        return y - areaY;
    }

    int32_t drawRunDescription( Image * image, const SavedRun & run, const FontType font, const int32_t areaX, const int32_t areaY, const int32_t areaWidth )
    {
        const int32_t x = areaX + 12;
        const int32_t width = areaWidth - 24;
        int32_t y = areaY + 8;

        const World & world = run.getWorld();
        const std::string health = std::to_string( world.hero.hp ) + "/" + std::to_string( world.hero.maxHp );
        if ( image != nullptr ) {
            const int32_t heartX = x + width - getTextWidth( health, FontType::normalWhite() ) - 18;
            const Image title = makeTextImage( Monster( world.hero.monsterId ).GetName(), largeGold() );
            if ( x + title.width() <= heartX ) {
                drawSprite( title, *image, x - 2, y );
            }
            else {
                // Long names need a smaller font.
                drawText( *image, Monster( world.hero.monsterId ).GetName(), FontType::normalYellow(), x, y + 6 );
            }
            drawHeart( *image, heartX, y + 8 );
            drawText( *image, health, FontType::normalWhite(), x + width, y + 6, Align::RIGHT );
        }
        y += 36;

        if ( run.getSetup().date != 0 ) {
            y += drawWrappedText( image, getDailyName( run.getSetup().date ), FontType::normalYellow(), x, y, width ) + 2;
        }

        const std::string floor = replaceNumber( replaceNumber( _( "Floor %{floor} of %{count}" ), "%{floor}", world.depth ), "%{count}", floorCount );
        y += drawWrappedText( image, floor + ". " + getThemeName( world.floor.theme ) + ".", FontType::normalYellow(), x, y, width ) + 6;

        for ( const std::pair<const char *, int32_t> & line :
              { std::pair<const char *, int32_t>{ _( "Turns" ), world.run.turns }, { _( "Kills" ), world.run.kills }, { _( "Gold" ), world.gold } } ) {
            if ( image != nullptr ) {
                drawText( *image, line.first, font, x, y );
                drawText( *image, std::to_string( line.second ), font, x + width, y, Align::RIGHT );
            }
            y += getLineHeight( font ) + 3;
        }
        y += 6;

        const int32_t itemsInRow = std::max( ( width + 2 ) / 34, 1 );
        const int32_t itemCount = static_cast<int32_t>( world.items.size() );
        for ( int32_t i = 0; i < itemCount && image != nullptr; ++i ) {
            const Point place{ x + ( i % itemsInRow ) * 34, y + ( i / itemsInRow ) * 34 };
            drawSprite( getSmallArtifact( world.items[static_cast<size_t>( i )].itemId ), *image, place.x, place.y );
            drawFrame( *image, { place.x, place.y, 32, 32 }, colorBlack );
        }
        y += ( itemCount + itemsInRow - 1 ) / itemsInRow * 34 + 6;

        return y - areaY;
    }
}

namespace
{
    // The list of all goals with their rewards. Returns false if the application is going to be closed.
    bool showGoals()
    {
        Image & canvas = getCanvas();
        const int32_t width = canvas.width();
        const int32_t height = canvas.height();

        const std::vector<FeatInfo> & feats = getFeats();
        const int32_t count = static_cast<int32_t>( feats.size() );
        const FontType font = getTextFont( canvas );
        const FontType yellowFont = getTextFont( canvas, FontColor::YELLOW );

        constexpr int32_t columns{ 2 };
        const int32_t rows = ( count + columns - 1 ) / columns;
        const int32_t top = 46;
        const int32_t rowHeight = std::min( ( height - top - 74 ) / std::max( rows, 1 ), 72 );
        const int32_t columnWidth = std::min( ( width - 30 ) / columns, 480 );
        const int32_t left = ( width - columns * columnWidth - 10 ) / 2;

        const std::vector<Button> buttons = makeButtons( canvas, height - 38, { { _( "Back" ), "Esc" } } );
        Background background( canvas, { { { width / 2, height / 3 }, width * 3 / 5 } }, 0 );

        const auto getArea = [left, rows, rowHeight, columnWidth]( const int32_t index ) {
            return Rect{ left + index / rows * ( columnWidth + 10 ), top + index % rows * rowHeight, columnWidth, rowHeight - 5 };
        };

        int32_t selected = 0;

        MenuLoop loop;
        while ( loop.next() ) {
            if ( loop.isPressed( { Key::KEY_ESCAPE, Key::KEY_G, Key::KEY_TAB, Key::KEY_ENTER, Key::KEY_KP_ENTER, Key::KEY_SPACE } )
                 || loop.isClicked( buttons.front().area ) ) {
                return true;
            }

            if ( loop.isPressed( { Key::KEY_W, Key::KEY_UP } ) || loop.getWheel() < 0 ) {
                selected = ( selected + count - 1 ) % count;
            }
            if ( loop.isPressed( { Key::KEY_S, Key::KEY_DOWN } ) || loop.getWheel() > 0 ) {
                selected = ( selected + 1 ) % count;
            }
            if ( loop.isPressed( { Key::KEY_A, Key::KEY_LEFT, Key::KEY_D, Key::KEY_RIGHT } ) ) {
                selected = std::min( ( selected + rows ) % ( rows * columns ), count - 1 );
            }
            for ( int32_t i = 0; i < count && loop.isMouseMoved(); ++i ) {
                if ( loop.isHovered( getArea( i ) ) ) {
                    selected = i;
                }
            }

            background.draw( canvas, loop.getDeltaTime() );

            const Image title = makeTextImage( _( "Goals" ), largeGold() );
            drawSprite( title, canvas, ( width - title.width() ) / 2, 8 );

            for ( int32_t i = 0; i < count; ++i ) {
                const FeatInfo & feat = feats[static_cast<size_t>( i )];
                const bool isDone = isFeatDone( feat );
                const Rect area = getArea( i );
                drawPanel( canvas, area, i == selected ? colorGoldBright : ( isDone ? colorGoldDark : colorStone ), 11 );

                const int32_t pictureY = area.y + ( area.height - 34 ) / 2;
                drawReward( canvas, feat, area.x + 6, pictureY, !isDone );
                if ( !isDone ) {
                    drawPadlock( canvas, area.x + 17, pictureY + 10 );
                }

                // The goal and its reward.
                const int32_t textX = area.x + 48;
                const int32_t textWidth = area.width - 48 - 22;
                const int32_t lineHeight = getLineHeight( font );
                const int32_t goalHeight = drawWrappedText( nullptr, _( feat.goal ), font, 0, 0, textWidth );
                int32_t y = area.y + std::max( ( area.height - goalHeight - lineHeight - 1 ) / 2, 1 );
                y += drawWrappedText( &canvas, _( feat.goal ), font, textX, y, textWidth ) + 1;
                drawText( canvas, getRewardName( feat ), isDone ? yellowFont : FontType{ font.size, FontColor::GRAY }, textX, y );

                if ( isDone ) {
                    drawTick( canvas, area.x + area.width - 19, area.y + area.height / 2 - 5 );
                }
                else if ( feat.getTotal != nullptr && feat.target > 1 ) {
                    const std::string progress = std::to_string( std::min( feat.getTotal( getRecords(), nullptr ), feat.target ) ) + "/" + std::to_string( feat.target );
                    drawText( canvas, progress, yellowFont, area.x + area.width - 8, y, Align::RIGHT );
                }
            }

            // What the reward does.
            const FeatInfo & feat = feats[static_cast<size_t>( selected )];
            const std::string reward
                = getRewardName( feat ) + ". " + ( feat.hero ? _( getHero( *feat.hero ).attackDescription ) : _( getItem( feat.itemId ).description ) );
            const int32_t rewardHeight = drawWrappedText( nullptr, reward, font, 0, 0, width - 40 );
            drawWrappedText( &canvas, reward, font, 20, height - 56 - rewardHeight / 2, width - 40, Align::CENTER );

            drawButton( canvas, buttons.front(), true );

            showCanvas();
        }

        return false;
    }
}

Dungeon::StartChoice Dungeon::showHeroSelection( const SavedRun * savedRun, const RunSetup & dailySetup, const std::string & notice )
{
    const std::vector<HeroInfo> & heroes = getHeroes();

    Cursor::Get().SetThemes( Cursor::POINTER );
    AudioManager::PlayMusicAsync( MUS::WARLOCK_CASTLE, Music::PlaybackMode::RESUME_AND_PLAY_INFINITE );

    Image & canvas = getCanvas();
    const int32_t width = canvas.width();
    const int32_t height = canvas.height();
    const bool isBig = height >= 700;

    std::vector<Card> cards;
    if ( savedRun != nullptr ) {
        const World & world = savedRun->getWorld();
        cards.push_back( { StartType::CONTINUE, world.heroType, world.hero.monsterId, _( "Continue" ), nullptr, {} } );
    }
    for ( const HeroInfo & hero : heroes ) {
        cards.push_back( { StartType::NEW_RUN, hero.type, hero.monsterIds.front(), _( hero.name ), getLock( hero.type ), {} } );
    }
    cards.push_back( { StartType::DAILY_RUN, dailySetup.heroType, getHero( dailySetup.heroType ).monsterIds.front(), _( "Daily run" ), nullptr, {} } );

    // The saved run is the first choice.
    size_t selected = 0;
    for ( size_t i = 0; i < cards.size() && savedRun == nullptr; ++i ) {
        if ( cards[i].type == lastChoice.type && ( cards[i].type == StartType::DAILY_RUN || cards[i].heroType == lastChoice.heroType ) ) {
            selected = i;
        }
    }

    // Cards are in one line at the bottom.
    const int32_t count = static_cast<int32_t>( cards.size() );
    const int32_t cardGap = 6;
    const int32_t cardWidth = std::min( ( width - 20 - cardGap * ( count - 1 ) ) / count, 130 );
    const int32_t cardHeight = std::clamp( height / 4, 104, 150 );
    const int32_t cardsY = height - cardHeight - 30;
    const int32_t cardsX = ( width - count * cardWidth - ( count - 1 ) * cardGap ) / 2;
    for ( int32_t i = 0; i < count; ++i ) {
        cards[static_cast<size_t>( i )].area = { cardsX + i * ( cardWidth + cardGap ), cardsY, cardWidth, cardHeight };
    }

    // All names must look the same.
    const bool isSmallFont
        = std::any_of( cards.begin(), cards.end(), [cardWidth]( const Card & card ) { return getTextWidth( card.name, FontType::normalWhite() ) > cardWidth - 6; } );

    const int32_t scale = cardsY >= 480 ? 3 : 2;
    const int32_t infoWidth = std::min( 340, width / 2 - 20 );
    const int32_t infoX = width / 2 + ( width - 640 ) / 16;
    const Point stage{ width / 4 + ( width - 640 ) / 10, cardsY - 36 };
    const Rect startArea{ stage.x - 140, 60, 280, cardsY - 70 };

    // Torches are on both sides of the creature.
    const int32_t torchX = std::min( { stage.x - 26, infoX - 26 - stage.x, 75 * scale } );
    const int32_t torchY = stage.y - 75 * scale;
    Background background( canvas, { { { stage.x - torchX, torchY }, width * 9 / 20 }, { { stage.x + torchX, torchY }, width * 9 / 20 } }, isBig ? 2 : 1 );

    auto animation = std::make_unique<fheroes2::RandomMonsterAnimation>( Monster( cards[selected].monsterId ), false );
    double animationTime = 0;

    // A new run replaces the saved one, so this choice must be made twice.
    bool isWarned = false;

    SettingsBar settings( canvas );

    const std::vector<FeatInfo> & feats = getFeats();
    const std::string goalsText
        = replaceNumber( replaceNumber( _( "Goals: %{done} of %{count}" ), "%{done}", static_cast<int32_t>( std::count_if( feats.begin(), feats.end(), isFeatDone ) ) ),
                         "%{count}", static_cast<int32_t>( feats.size() ) );
    const int32_t goalsWidth = 18 + getTextWidth( goalsText, FontType::smallWhite() );
    const Rect goalsArea{ width - 10 - goalsWidth, 32, goalsWidth, 13 };

    const char * storyText = _( "The story" );
    const int32_t storyWidth = 18 + getTextWidth( storyText, FontType::smallWhite() );
    const Rect storyArea{ goalsArea.x - 14 - storyWidth, goalsArea.y, storyWidth, 13 };

    const char * realTimeText = _( "Real time: monsters never wait" );
    const char * turnsText = _( "Turns: monsters move after you" );
    const Rect clockArea{ 10, 32, 18 + std::max( getTextWidth( realTimeText, FontType::smallWhite() ), getTextWidth( turnsText, FontType::smallWhite() ) ), 13 };

    // The developer panel.
    const Rect devArea{ width - 48, height - 20, 40, 13 };

    MenuLoop loop;
    while ( loop.next() ) {
        const size_t previous = selected;

        if ( settings.update( loop ) ) {
            toggleFullScreen();
            return showHeroSelection( savedRun, dailySetup, notice );
        }

        if ( loop.isPressed( { Key::KEY_ESCAPE } ) ) {
            return {};
        }
        if ( loop.isPressed( { Key::KEY_T } ) || loop.isClicked( clockArea ) ) {
            getRecords().isRealTime = !getRecords().isRealTime;
            saveRecords();
        }
        if ( loop.isPressed( { Key::KEY_G, Key::KEY_TAB } ) || loop.isClicked( goalsArea ) ) {
            if ( !showGoals() ) {
                return {};
            }
            continue;
        }
        if ( loop.isPressed( { Key::KEY_J } ) || loop.isClicked( storyArea ) ) {
            if ( !showJournal() ) {
                return {};
            }
            // The size of the canvas could have been changed there.
            return showHeroSelection( savedRun, dailySetup, notice );
        }
        if ( loop.isPressed( { Key::KEY_A, Key::KEY_LEFT, Key::KEY_W, Key::KEY_UP } ) || loop.getWheel() < 0 ) {
            selected = ( selected + cards.size() - 1 ) % cards.size();
        }
        if ( loop.isPressed( { Key::KEY_D, Key::KEY_RIGHT, Key::KEY_S, Key::KEY_DOWN } ) || loop.getWheel() > 0 ) {
            selected = ( selected + 1 ) % cards.size();
        }

        if ( loop.isPressed( { Key::KEY_F1, Key::KEY_BACKQUOTE } ) || loop.isClicked( devArea ) ) {
            return { StartType::TEST_RUN, cards[selected].heroType };
        }

        bool isStarted = loop.isPressed( { Key::KEY_ENTER, Key::KEY_KP_ENTER, Key::KEY_SPACE } ) || loop.isClicked( startArea );
        for ( size_t i = 0; i < cards.size(); ++i ) {
            if ( loop.isMouseMoved() && loop.isHovered( cards[i].area ) ) {
                selected = i;
            }
            if ( loop.isClicked( cards[i].area ) ) {
                selected = i;
                isStarted = true;
            }
        }

        const Card & card = cards[selected];

        if ( selected != previous ) {
            animation = std::make_unique<fheroes2::RandomMonsterAnimation>( Monster( card.monsterId ), false );
            animationTime = 0;
            isWarned = false;
            AudioManager::PlaySound( fheroes2::getMonsterData( card.monsterId ).sounds.movement );
        }

        if ( isStarted && card.lock != nullptr ) {
            AudioManager::PlaySound( M82::BADLUCK );
            isStarted = false;
        }

        if ( isStarted && savedRun != nullptr && card.type != StartType::CONTINUE && !isWarned ) {
            isWarned = true;
            isStarted = false;
        }

        if ( isStarted ) {
            lastChoice = { card.type, card.heroType };
            if ( card.type == StartType::CONTINUE ) {
                lastChoice.type = savedRun->getSetup().date != 0 ? StartType::DAILY_RUN : StartType::NEW_RUN;
            }
            AudioManager::PlaySound( fheroes2::getMonsterData( card.monsterId ).sounds.meleeAttack );
            return { card.type, card.heroType };
        }

        animationTime += loop.getDeltaTime();
        if ( animationTime >= 110 ) {
            animationTime = 0;
            animation->increment();
        }

        background.draw( canvas, loop.getDeltaTime() );

        const Image title = scaleImage( makeTextImage( _( "The Dungeon" ), largeGold() ), isBig ? 2 : 1 );
        drawSprite( title, canvas, ( width - title.width() ) / 2, isBig ? 20 : 10 );
        drawText( canvas, notice.empty() ? _( "Who goes down next?" ) : notice, FontType::normalWhite(), width / 2, isBig ? 88 : 40, Align::CENTER );

        const int32_t bodyCenter = getBodyCenter( animation->icnFile(), getStandingFrame( card.monsterId ) );

        // Shadow under the feet.
        for ( int32_t y = -6; y <= 6; ++y ) {
            const int32_t half = static_cast<int32_t>( 40 * scale * std::sqrt( 1 - y * y / 49.0 ) );
            applyTable( canvas, { stage.x - half, stage.y + y * scale / 2, 2 * half, std::max( scale / 2, 1 ) }, getDarkTable( 9 ) );
        }
        drawCreature( canvas, animation->icnFile(), animation->frameId(), { stage.x - bodyCenter * scale, stage.y }, scale,
                      card.lock != nullptr ? &getSilhouetteTable() : nullptr );

        // Description. Its height is measured first.
        const FontType textFont = isBig ? FontType::normalWhite() : FontType::smallWhite();
        const auto drawDescription = [&card, savedRun, &dailySetup, &textFont, infoWidth]( Image * image, const int32_t x, const int32_t y ) {
            if ( card.type == StartType::CONTINUE ) {
                return drawRunDescription( image, *savedRun, textFont, x, y, infoWidth );
            }
            if ( card.type == StartType::DAILY_RUN ) {
                return drawDailyDescription( image, dailySetup, textFont, x, y, infoWidth );
            }
            return drawHeroDescription( image, getHero( card.heroType ), card.lock, textFont, x, y, infoWidth );
        };

        const int32_t infoHeight = drawDescription( nullptr, 0, 0 );
        const Rect infoArea{ infoX, std::max( 64, ( cardsY + 40 - infoHeight ) / 2 ), infoWidth, infoHeight };
        drawPanel( canvas, infoArea, colorGoldDark, 11 );
        drawDescription( &canvas, infoArea.x, infoArea.y );

        for ( size_t i = 0; i < cards.size(); ++i ) {
            drawCard( canvas, cards[i], i == selected, isSmallFont );
        }

        settings.draw( canvas, loop );
        drawKeyName( canvas, "T", clockArea.x + 7, clockArea.y );
        drawText( canvas, getRecords().isRealTime ? realTimeText : turnsText, loop.isHovered( clockArea ) ? FontType::smallYellow() : FontType::smallWhite(),
                  clockArea.x + 18, clockArea.y + 2 );
        drawKeyName( canvas, "J", storyArea.x + 7, storyArea.y );
        drawText( canvas, storyText, loop.isHovered( storyArea ) ? FontType::smallYellow() : FontType::smallWhite(), storyArea.x + 18, storyArea.y + 2 );
        drawKeyName( canvas, "G", goalsArea.x + 7, goalsArea.y );
        drawKeyName( canvas, "F1", devArea.x + 9, devArea.y );
        drawText( canvas, "Dev", loop.isHovered( devArea ) ? FontType::smallYellow() : FontType::smallWhite(), devArea.x + 22, devArea.y + 2 );
        drawText( canvas, goalsText, loop.isHovered( goalsArea ) ? FontType::smallYellow() : FontType::smallWhite(), goalsArea.x + 18, goalsArea.y + 2 );

        if ( isWarned ) {
            drawText( canvas, _( "The saved run will be lost, and the servant too! Press Enter again to start a new one." ), FontType::normalYellow(), width / 2, height - 21, Align::CENTER );
        }
        else {
            drawText( canvas, _( "A / D or mouse: choose     Enter: start     Esc: quit" ), FontType::smallWhite(), width / 2, height - 18, Align::CENTER );
        }

        showCanvas();
    }

    return {};
}

PauseResult Dungeon::showPause( const World & world )
{
    Cursor::Get().SetThemes( Cursor::POINTER );

    Image & canvas = getCanvas();
    const int32_t width = canvas.width();
    const int32_t height = canvas.height();

    // The game is visible behind the menu.
    grabScreen();

    Image back;
    back._disableTransformLayer();
    back.resize( width, height );
    fheroes2::Copy( canvas, back );
    applyTable( back, { 0, 0, width, height }, getDarkTable( 11 ) );
    // Nothing may disturb the settings and the title.
    fill( back, 0, 0, width, 38, colorBlack );

    const std::vector<Button> buttons = makeButtons( canvas, height - 38, { { _( "Continue" ), "Esc" }, { _( "Restart" ), "R" }, { _( "Save and leave" ), "Q" },
                                                                                { getRecords().isRealTime ? _( "Real time" ) : _( "Turns" ), "T" } } );

    const int32_t sideWidth = std::min( isBigCanvas( canvas ) ? 280 : 220, width / 3 );
    const FontType textFont = getTextFont( canvas );
    const FontType yellowFont = getTextFont( canvas, FontColor::YELLOW );
    const int32_t lineHeight = getLineHeight( textFont );

    const Rect itemsArea{ 10, 42, width - sideWidth - 28, height - 42 - 50 };
    const Rect sideArea{ itemsArea.x + itemsArea.width + 8, itemsArea.y, sideWidth, itemsArea.height };

    // Descriptions are never cut: rows are as high as the longest of them.
    const auto getRowHeight = [&world, &itemsArea]( const int32_t columnCount, const FontType font ) {
        int32_t result = 40;
        for ( const OwnedItem & item : world.items ) {
            const int32_t textWidth = ( itemsArea.width - 20 ) / columnCount - 48;
            result = std::max( result, getLineHeight( font ) + 7 + drawWrappedText( nullptr, getDescription( world, item.itemId ), font, 0, 0, textWidth ) );
        }
        return result;
    };

    const int32_t itemCount = static_cast<int32_t>( world.items.size() );
    int32_t columns = 1;
    FontType itemFont = textFont;
    int32_t rowHeight = getRowHeight( columns, itemFont );
    if ( itemsArea.width >= 560 && itemCount * rowHeight > itemsArea.height - 16 ) {
        columns = 2;
        itemFont = FontType::smallWhite();
        rowHeight = getRowHeight( columns, itemFont );
    }

    const int32_t rows = std::max( ( itemsArea.height - 16 ) / rowHeight, 1 );
    const int32_t maxStart = std::max( 0, ( itemCount + columns - 1 ) / columns - rows );
    int32_t start = 0;
    size_t selected = 0;

    SettingsBar settings( canvas );

    MenuLoop loop;
    while ( loop.next() ) {
        if ( settings.update( loop ) ) {
            return PauseResult::TOGGLE_FULL_SCREEN;
        }
        if ( loop.isPressed( { Key::KEY_ESCAPE, Key::KEY_SPACE, Key::KEY_P, Key::KEY_TAB } ) || loop.isClicked( buttons[0].area ) ) {
            return PauseResult::CONTINUE;
        }
        if ( loop.isPressed( { Key::KEY_R } ) || loop.isClicked( buttons[1].area ) ) {
            return PauseResult::RESTART;
        }
        if ( loop.isPressed( { Key::KEY_Q } ) || loop.isClicked( buttons[2].area ) ) {
            return PauseResult::LEAVE;
        }
        if ( loop.isPressed( { Key::KEY_T } ) || loop.isClicked( buttons[3].area ) ) {
            return PauseResult::TOGGLE_REAL_TIME;
        }
        if ( loop.isPressed( { Key::KEY_ENTER, Key::KEY_KP_ENTER } ) ) {
            switch ( selected ) {
            case 1:
                return PauseResult::RESTART;
            case 2:
                return PauseResult::LEAVE;
            case 3:
                return PauseResult::TOGGLE_REAL_TIME;
            default:
                return PauseResult::CONTINUE;
            }
        }

        if ( loop.isPressed( { Key::KEY_A, Key::KEY_LEFT } ) ) {
            selected = ( selected + buttons.size() - 1 ) % buttons.size();
        }
        if ( loop.isPressed( { Key::KEY_D, Key::KEY_RIGHT } ) ) {
            selected = ( selected + 1 ) % buttons.size();
        }
        if ( loop.isMouseMoved() ) {
            for ( size_t i = 0; i < buttons.size(); ++i ) {
                if ( loop.isHovered( buttons[i].area ) ) {
                    selected = i;
                }
            }
        }
        if ( loop.isPressed( { Key::KEY_W, Key::KEY_UP } ) || loop.getWheel() < 0 ) {
            start = std::max( start - 1, 0 );
        }
        if ( loop.isPressed( { Key::KEY_S, Key::KEY_DOWN } ) || loop.getWheel() > 0 ) {
            start = std::min( start + 1, maxStart );
        }

        fheroes2::Copy( back, canvas );

        const Image title = makeTextImage( _( "Pause" ), largeGold() );
        drawSprite( title, canvas, ( width - title.width() ) / 2, 8 );
        settings.draw( canvas, loop );

        // ---------------- Items
        drawPanel( canvas, itemsArea, colorGoldDark, 11 );
        if ( itemCount == 0 ) {
            drawWrappedText( &canvas, _( "No artifacts yet, and I did not send you down for the fresh air. Look in chests, treasure rooms and arenas." ), FontType::normalWhite(), itemsArea.x + 20,
                             itemsArea.y + itemsArea.height / 2 - 20, itemsArea.width - 40, Align::CENTER );
        }

        const int32_t columnWidth = ( itemsArea.width - 20 ) / columns;
        for ( int32_t i = 0; i < rows * columns; ++i ) {
            const int32_t index = start * columns + i;
            if ( index >= itemCount ) {
                break;
            }

            const ItemInfo & item = getItem( world.items[static_cast<size_t>( index )].itemId );
            const int32_t x = itemsArea.x + 10 + ( i % columns ) * columnWidth;
            const int32_t y = itemsArea.y + 9 + ( i / columns ) * rowHeight;
            drawSprite( getSmallArtifact( item.id ), canvas, x, y + 1 );
            drawFrame( canvas, { x, y + 1, 32, 32 }, colorBlack );

            const int32_t textWidth = columnWidth - 48;
            fheroes2::Text name( _( item.name ), FontType{ itemFont.size, FontColor::YELLOW } );
            name.fitToOneRow( textWidth );
            name.draw( x + 40, y, canvas );
            drawWrappedText( &canvas, getDescription( world, item.id ), itemFont, x + 40, y + getLineHeight( itemFont ) + 1, textWidth );
        }

        if ( maxStart > 0 ) {
            const int32_t total = itemsArea.height - 12;
            const int32_t size = total * rows / ( rows + maxStart );
            const int32_t x = itemsArea.x + itemsArea.width - 7;
            fill( canvas, x, itemsArea.y + 6, 3, total, colorBlack );
            fill( canvas, x, itemsArea.y + 6 + ( total - size ) * start / maxStart, 3, size, colorGold );
        }

        // ---------------- Hero and controls
        drawPanel( canvas, sideArea, colorGoldDark, 11 );
        const HeroInfo & hero = getHero( world.heroType );
        const int32_t x = sideArea.x + 10;
        const int32_t textWidth = sideArea.width - 20;
        int32_t y = sideArea.y + 8;
        drawText( canvas, _( hero.name ), FontType::normalYellow(), x, y );
        y += 19;
        y += drawWrappedText( &canvas, _( hero.attackDescription ), textFont, x, y, textWidth ) + 5;
        drawText( canvas, _( hero.abilityName ), yellowFont, x, y );
        y += lineHeight + 1;
        y += drawWrappedText( &canvas, _( hero.abilityDescription ), textFont, x, y, textWidth ) + 8;

        const std::array<std::pair<const char *, int32_t>, 3> stats{
            { { _( "Damage" ), world.stats.damage }, { _( "Critical hits, %" ), world.stats.criticalChance }, { _( "Armor" ), world.stats.armor } } };
        for ( const std::pair<const char *, int32_t> & stat : stats ) {
            drawText( canvas, stat.first, textFont, x, y );
            drawText( canvas, std::to_string( stat.second ), yellowFont, x + textWidth, y, Align::RIGHT );
            y += lineHeight + 1;
        }

        const std::array<std::pair<const char *, const char *>, 7> controls{
            { { "WASD", _( "walk" ) },
              { _( "Arrows" ), _( "attack" ) },
              { _( "Space" ), _( "ability" ) },
              { "1", _( "drink mercury" ) },
              { "2", _( "drop a bomb" ) },
              { "3", _( "freeze enemies" ) },
              // Nobody waits in the real time.
              { getRecords().isRealTime ? _( "Shift" ) : "E", getRecords().isRealTime ? _( "dash" ) : _( "wait one turn" ) } } };
        const int32_t controlHeight = lineHeight + 6;
        y = std::max( y + 8, sideArea.y + sideArea.height - 6 - controlHeight * static_cast<int32_t>( controls.size() ) );
        for ( const std::pair<const char *, const char *> & control : controls ) {
            if ( y + 14 > sideArea.y + sideArea.height ) {
                break;
            }
            drawKeyName( canvas, control.first, x + 23, y );
            drawText( canvas, control.second, textFont, x + 53, isBigCanvas( canvas ) ? y - 1 : y + 2 );
            y += controlHeight;
        }

        for ( size_t i = 0; i < buttons.size(); ++i ) {
            drawButton( canvas, buttons[i], i == selected );
        }

        showCanvas();
    }

    return PauseResult::LEAVE;
}

bool Dungeon::showResults( const World & world, const RunReport & report, const std::vector<const FeatInfo *> & reachedGoals )
{
    const bool isVictory = world.state == RunState::VICTORY;

    Cursor::Get().SetThemes( Cursor::POINTER );
    if ( isVictory ) {
        AudioManager::PlayMusicAsync( MUS::VICTORY, Music::PlaybackMode::PLAY_ONCE );
    }
    else if ( AudioManager::isExternalMusicFileAvailable( MUS::LOSTGAME ) ) {
        AudioManager::PlayMusicAsync( MUS::LOSTGAME, Music::PlaybackMode::PLAY_ONCE );
    }
    else {
        // This melody exists only as an external file.
        AudioManager::PlayMusicAsync( MUS::SWAMP, Music::PlaybackMode::RESUME_AND_PLAY_INFINITE );
    }

    Image & canvas = getCanvas();
    const int32_t width = canvas.width();
    const int32_t height = canvas.height();

    const int32_t scale = height >= 700 ? 3 : 2;
    const Point stage{ width / 4, height * 11 / 20 };
    Background background( canvas, { { { width / 2 - 14, height / 5 + 20 }, width * 3 / 5 } }, scale - 1 );

    const std::vector<Button> buttons = makeButtons( canvas, height - 40, { { replaceText( _( "Next %{name}" ), "%{name}", _( getHero( world.heroType ).name ) ), "R" }, { _( "Choose another" ), "Esc" } } );
    size_t selected = 0;

    const int icnId = getMonsterIcn( world.hero.monsterId );
    const int32_t standingFrame = getStandingFrame( world.hero.monsterId );
    const std::vector<int> deathFrames = AnimationReference( world.hero.monsterId ).getAnimationVector( Monster_Info::KILL );

    // The one who killed the hero stands in front of him.
    const EnemyInfo * killer = isVictory ? nullptr : getKiller( world );
    const int32_t killerId = killer != nullptr ? killer->monsterId : 0;
    const int32_t heroX = killerId > 0 ? stage.x - 34 * scale : stage.x;

    struct ResultLine
    {
        const char * name;
        int32_t value;
        // The best result before this run or 0.
        int32_t record;
        bool isRecord;
    };

    const std::array<ResultLine, 6> stats{ { { _( "Floor" ), world.depth, report.previous.bestFloor, report.isBestFloor },
                                             { _( "Turns" ), world.run.turns, isVictory ? report.previous.fastestWin : 0, report.isFastestWin },
                                             { _( "Kills" ), world.run.kills, report.previous.mostKills, report.isMostKills },
                                             { _( "Best combo" ), world.run.bestCombo, 0, false },
                                             { _( "Gold" ), world.run.goldCollected, 0, false },
                                             { _( "Damage dealt" ), world.run.damageDealt, 0, false } } };

    // If nothing was reached there is still something to try next.
    std::vector<const FeatInfo *> shownGoals = reachedGoals;
    for ( const FeatInfo & feat : getFeats() ) {
        if ( reachedGoals.empty() && shownGoals.size() < 2 && !isFeatDone( feat ) ) {
            shownGoals.push_back( &feat );
        }
    }

    // New creatures are more important if there is not enough space.
    std::stable_sort( shownGoals.begin(), shownGoals.end(), []( const FeatInfo * left, const FeatInfo * right ) { return left->hero && !right->hero; } );
    constexpr int32_t goalHeight{ 38 };
    const int32_t goalsX = std::max( stage.x - 150, 10 );
    shownGoals.resize( std::min( shownGoals.size(), static_cast<size_t>( std::max( ( height - 46 - stage.y - 70 ) / goalHeight, 1 ) ) ) );
    const int32_t goalsTop = height - 46 - goalHeight * static_cast<int32_t>( shownGoals.size() );

    // The words of the warlock are above the numbers.
    const int32_t servantNumber = getServantCount();
    const std::string remark = getRunRemark( world );
    const FontType remarkFont = getTextFont( canvas );
    const Image & warlock = getWarlockPortrait();
    const int32_t remarkWidth = std::min( width / 2 - 30, 300 ) - warlock.width() - 20;
    const int32_t remarkTextHeight = drawWrappedText( nullptr, remark, remarkFont, 0, 0, remarkWidth );
    const int32_t remarkHeight = std::max( remarkTextHeight + 10, warlock.height() + 4 );

    const int32_t statHeight = height < 500 ? 18 : 21;

    MenuLoop loop;
    while ( loop.next() ) {
        // The player was probably pressing keys when the hero died.
        const bool isReady = loop.getTime() > 450;

        if ( loop.isPressed( { Key::KEY_F4 } ) ) {
            toggleFullScreen();
            return showResults( world, report, reachedGoals );
        }

        if ( loop.isPressed( { Key::KEY_R } ) || loop.isClicked( buttons[0].area ) ) {
            return true;
        }
        if ( loop.isPressed( { Key::KEY_ESCAPE, Key::KEY_Q } ) || loop.isClicked( buttons[1].area ) ) {
            return false;
        }
        if ( isReady && loop.isPressed( { Key::KEY_ENTER, Key::KEY_KP_ENTER, Key::KEY_SPACE } ) ) {
            return selected == 0;
        }
        if ( isReady && loop.isPressed( { Key::KEY_A, Key::KEY_LEFT, Key::KEY_D, Key::KEY_RIGHT, Key::KEY_TAB } ) ) {
            selected = 1 - selected;
        }
        if ( loop.isMouseMoved() ) {
            for ( size_t i = 0; i < buttons.size(); ++i ) {
                if ( loop.isHovered( buttons[i].area ) ) {
                    selected = i;
                }
            }
        }

        background.draw( canvas, loop.getDeltaTime() );

        const Image title = scaleImage( makeTextImage( isVictory ? _( "Victory!" ) : _( "Servant lost" ), isVictory ? largeGold() : largeSilver() ), scale );
        drawSprite( title, canvas, ( width - title.width() ) / 2, 8 );
        const int32_t top = 16 + title.height();

        int32_t frame = standingFrame;
        const size_t deathFrame = static_cast<size_t>( std::max( loop.getTime() - 300, 0.0 ) / 130 );
        if ( !isVictory && !deathFrames.empty() && loop.getTime() > 300 ) {
            frame = deathFrames[std::min( deathFrame, deathFrames.size() - 1 )];
        }
        drawCreature( canvas, icnId, frame, { heroX - getBodyCenter( icnId, standingFrame ) * scale, stage.y }, scale );
        if ( killerId > 0 ) {
            const int killerIcn = getMonsterIcn( killerId );
            const int32_t killerFrame = getStandingFrame( killerId );
            drawCreature( canvas, killerIcn, killerFrame, { stage.x + 30 * scale + getBodyCenter( killerIcn, killerFrame ) * scale, stage.y }, scale, nullptr, true );
        }
        std::string name = replaceNumber( replaceText( _( "%{name}, servant No. %{number}" ), "%{name}", _( getHero( world.heroType ).name ) ), "%{number}", servantNumber );
        if ( report.date != 0 ) {
            name += ". " + getDailyName( report.date );
            if ( !report.isDailyResult ) {
                name += std::string( " " ) + _( "(practice)" );
            }
        }
        drawText( canvas, name, FontType::normalYellow(), stage.x, stage.y + 14, Align::CENTER );
        if ( !isVictory && !world.run.killer.empty() ) {
            int32_t y = stage.y + 33;
            y += drawWrappedText( &canvas, replaceText( _( "Killed by: %{name}" ), "%{name}", world.run.killer ), FontType::normalWhite(), stage.x - width / 5, y,
                                  width * 2 / 5, Align::CENTER );
            if ( killer != nullptr ) {
                // It is explained there how to beat this enemy.
                drawWrappedText( &canvas, _( killer->description ), FontType::smallWhite(), stage.x - width / 5, y + 3, width * 2 / 5, Align::CENTER );
            }
        }

        // Numbers grow from zero.
        const double progress = std::min( loop.getTime() / 700, 1.0 );
        const int32_t statsWidth = std::min( width / 2 - 30, 300 );
        const Rect remarkArea{ width / 2 + 10, top, statsWidth, remarkHeight };
        drawPanel( canvas, remarkArea, colorGoldDark, 11 );
        drawSprite( warlock, canvas, remarkArea.x + 2, remarkArea.y + 2 );
        drawWrappedText( &canvas, remark, remarkFont, remarkArea.x + warlock.width() + 11, remarkArea.y + ( remarkHeight - remarkTextHeight ) / 2 + 1, remarkWidth );

        const Rect statsArea{ remarkArea.x, remarkArea.y + remarkHeight + 6, statsWidth, 18 + statHeight * static_cast<int32_t>( stats.size() ) };
        drawPanel( canvas, statsArea, colorGoldDark, 11 );
        for ( size_t i = 0; i < stats.size(); ++i ) {
            const int32_t y = statsArea.y + 11 + static_cast<int32_t>( i ) * statHeight;
            const int32_t right = statsArea.x + statsArea.width - 14;
            drawText( canvas, stats[i].name, FontType::normalWhite(), statsArea.x + 14, y );
            drawText( canvas, std::to_string( static_cast<int32_t>( stats[i].value * progress ) ), FontType::normalYellow(), right, y, Align::RIGHT );
            if ( progress < 1 ) {
                continue;
            }

            const int32_t noteRight = right - getTextWidth( std::to_string( stats[i].value ), FontType::normalYellow() ) - 8;
            if ( stats[i].isRecord ) {
                // It blinks for a moment.
                const bool isBright = loop.getTime() > 1900 || static_cast<int32_t>( loop.getTime() / 150 ) % 2 == 0;
                drawText( canvas, _( "New record!" ), isBright ? FontType::smallYellow() : FontType::smallWhite(), noteRight, y + 3, Align::RIGHT );
            }
            else if ( stats[i].record > 0 ) {
                drawText( canvas, replaceNumber( _( "best %{number}" ), "%{number}", stats[i].record ), FontType::smallWhite(), noteRight, y + 3, Align::RIGHT );
            }
        }

        // ---------------- Goals
        int32_t goalsY = goalsTop;
        if ( reachedGoals.empty() && !shownGoals.empty() ) {
            drawText( canvas, _( "Next goals" ), FontType::smallYellow(), goalsX, goalsY - 14 );
        }
        for ( const FeatInfo * feat : shownGoals ) {
            const bool isReached = !reachedGoals.empty();
            drawReward( canvas, *feat, goalsX, goalsY, !isReached );

            const std::string text = isReached ? replaceText( _( "Unlocked: %{name}" ), "%{name}", getRewardName( *feat ) ) : _( feat->goal );
            const FontType font = isReached ? FontType::normalYellow() : FontType::smallWhite();
            const int32_t textWidth = std::min( width / 2 - 14 - goalsX, 330 ) - 42;
            const int32_t textHeight = drawWrappedText( nullptr, text, font, 0, 0, textWidth );
            drawWrappedText( &canvas, text, font, goalsX + 42, goalsY + ( 34 - textHeight ) / 2, textWidth );
            goalsY += goalHeight;
        }

        const int32_t itemsY = statsArea.y + statsArea.height + 10;
        const int32_t itemsInRow = std::max( ( width - 10 - statsArea.x ) / 34, 1 );
        const ItemInfo * hovered = nullptr;
        for ( size_t i = 0; i < world.items.size(); ++i ) {
            const Rect area{ statsArea.x + ( static_cast<int32_t>( i ) % itemsInRow ) * 34, itemsY + ( static_cast<int32_t>( i ) / itemsInRow ) * 34, 32, 32 };
            if ( area.y + 34 > height - 60 ) {
                break;
            }

            drawSprite( getSmallArtifact( world.items[i].itemId ), canvas, area.x, area.y );
            drawFrame( canvas, area, loop.isHovered( area ) ? colorWhite : colorBlack );
            if ( loop.isHovered( area ) ) {
                hovered = &getItem( world.items[i].itemId );
            }
        }
        if ( hovered != nullptr ) {
            const std::string text = std::string( _( hovered->name ) ) + ": " + _( hovered->description );
            drawText( canvas, text, FontType::smallWhite(), width / 2, height - 56, Align::CENTER );
        }

        for ( size_t i = 0; i < buttons.size(); ++i ) {
            drawButton( canvas, buttons[i], i == selected );
        }

        showCanvas();
    }

    return false;
}

// ---------------------------------------------------------------- Sounds

namespace
{
    // Louder sounds take the place of others if there are too many of them.
    enum class Importance : uint8_t
    {
        USUAL,
        // Something that the hero does or gets.
        HERO,
        // It must be always heard.
        GREAT
    };

    struct Voice
    {
        int channel{ -1 };
        Importance importance{ Importance::USUAL };
        uint64_t startTime{ 0 };
    };

    // Many things happen at once in this game. The same sound is not repeated within a short time and the number of sounds is limited, otherwise it is just a loud
    // noise. Sounds come from the place where something happens.
    void playSound( const int sound, const Importance importance, const Pos & place, const World & world )
    {
        static const fheroes2::Time timer;
        static std::map<int, uint64_t> lastTimes;
        static std::vector<Voice> voices;

        constexpr size_t maxVoices{ 7 };
        constexpr uint64_t shortestPause{ 60 };
        // Nobody can distinguish sounds that start together.
        constexpr uint64_t startPeriod{ 90 };
        constexpr ptrdiff_t maxUsualStarts{ 3 };

        if ( sound == M82::UNKNOWN ) {
            return;
        }

        const uint64_t now = timer.getMs() + 1000;
        uint64_t & last = lastTimes[sound];
        if ( now < last + shortestPause ) {
            return;
        }

        voices.erase( std::remove_if( voices.begin(), voices.end(), []( const Voice & voice ) { return !Mixer::isPlaying( voice.channel ); } ), voices.end() );

        if ( importance == Importance::USUAL
             && std::count_if( voices.begin(), voices.end(), [now]( const Voice & voice ) { return now < voice.startTime + startPeriod; } ) >= maxUsualStarts ) {
            return;
        }

        if ( voices.size() >= maxVoices ) {
            const auto weakest = std::min_element( voices.begin(), voices.end(), []( const Voice & left, const Voice & right ) {
                return left.importance != right.importance ? left.importance < right.importance : left.startTime < right.startTime;
            } );
            if ( weakest->importance > importance ) {
                return;
            }
            Mixer::Stop( weakest->channel );
            voices.erase( weakest );
        }

        const int channel = AudioManager::PlaySound( sound );
        if ( channel < 0 ) {
            return;
        }
        last = now;
        voices.push_back( { channel, importance, now } );

        if ( importance == Importance::GREAT ) {
            return;
        }

        // The same sound is never exactly the same.
        static std::minstd_rand generator;
        int32_t quietness = static_cast<int32_t>( generator() % 20 ) + ( importance == Importance::USUAL ? 25 : 0 );

        const Pos way = place - world.hero.pos;
        const float distance = std::hypot( static_cast<float>( way.x ), static_cast<float>( way.y ) );
        quietness += std::min( static_cast<int32_t>( distance * 11 ), 130 );
        if ( !world.floor.at( place ).isVisible ) {
            quietness += 45;
        }

        // 0 is in front of the listener, 90 is on the right side.
        const int32_t angle = std::clamp( way.x * 11, -75, 75 );
        Mixer::setPosition( channel, static_cast<int16_t>( angle < 0 ? angle + 360 : angle ), static_cast<uint8_t>( std::min( quietness, 215 ) ) );
    }

    const fheroes2::MonsterSound * getSounds( const Event & event, const World & world )
    {
        int32_t monsterId = event.monsterId;
        if ( monsterId <= 0 && event.actorId == heroId ) {
            monsterId = world.hero.monsterId;
        }
        if ( monsterId <= 0 ) {
            const auto iter = std::find_if( world.enemies.begin(), world.enemies.end(), [&event]( const Actor & actor ) { return actor.id == event.actorId; } );
            if ( iter != world.enemies.end() ) {
                monsterId = iter->monsterId;
            }
        }

        if ( monsterId <= Monster::UNKNOWN || monsterId >= Monster::MONSTER_COUNT ) {
            return nullptr;
        }

        return &fheroes2::getMonsterData( monsterId ).sounds;
    }

    int getAbilitySound( const HeroType type )
    {
        switch ( type ) {
        case HeroType::PIKEMAN:
            return M82::BLOODLUS;
        case HeroType::WOLF:
            return M82::WOLFWNCE;
        case HeroType::ELF:
            return M82::ARCHSHOT;
        case HeroType::VAMPIRE:
            return M82::VAMPEXT1;
        case HeroType::ROGUE:
            return M82::MIRRORIM;
        case HeroType::MAGE:
            return M82::TELPTIN;
        default:
            break;
        }

        return M82::UNKNOWN;
    }

    int getExplosionSound( const Element element )
    {
        switch ( element ) {
        case Element::FIRE:
            return M82::FIREBALL;
        case Element::ICE:
            return M82::COLDRING;
        case Element::LIGHTNING:
            return M82::LIGHTBLT;
        case Element::POISON:
            return M82::LICHEXPL;
        case Element::HOLY:
            return M82::MASSBLES;
        default:
            break;
        }

        return M82::METEOR;
    }

    void playMusic( const World & world, const bool isBoss )
    {
        int track = MUS::UNKNOWN;

        if ( isBoss ) {
            track = world.floor.theme == Theme::CRYPT ? MUS::BATTLE1 : ( world.floor.theme == Theme::WARRENS ? MUS::BATTLE2 : MUS::BATTLE3 );
        }
        else {
            switch ( world.floor.theme ) {
            case Theme::CRYPT:
                track = world.depth % 2 != 0 ? MUS::NECROMANCER_CASTLE : MUS::SWAMP;
                break;
            case Theme::WARRENS:
                track = world.depth % 2 != 0 ? MUS::BARBARIAN_CASTLE : MUS::DIRT;
                break;
            default:
                track = world.depth % 2 != 0 ? MUS::LAVA : MUS::WARLOCK_CASTLE;
                break;
            }
        }

        AudioManager::PlayMusicAsync( track, Music::PlaybackMode::RESUME_AND_PLAY_INFINITE );
    }
}

void Dungeon::playEventSound( const Event & event, const World & world )
{
    const fheroes2::MonsterSound * sounds = getSounds( event, world );

    const Importance usual = event.actorId == heroId ? Importance::HERO : Importance::USUAL;
    const Pos place = event.to == Pos{} ? world.hero.pos : event.to;
    const auto play = [&usual, &place, &world]( const int sound ) { playSound( sound, usual, place, world ); };
    const auto playGreat = [&place, &world]( const int sound ) { playSound( sound, Importance::GREAT, place, world ); };

    switch ( event.type ) {
    case EventType::MOVE:
        if ( event.value == 3 ) {
            play( M82::TELPTOUT );
        }
        else if ( event.value == 1 && sounds != nullptr ) {
            play( sounds->movement );
        }
        break;
    case EventType::ATTACK:
        if ( sounds != nullptr ) {
            play( sounds->meleeAttack );
        }
        break;
    case EventType::PROJECTILE:
        switch ( static_cast<Projectile>( event.value ) ) {
        case Projectile::ARROW:
            play( M82::ELF_SHOT );
            break;
        case Projectile::MAGIC:
            play( M82::MAGESHOT );
            break;
        case Projectile::FIREBALL:
            play( M82::DRGNATTK );
            break;
        case Projectile::ICE:
            play( M82::COLDRAY );
            break;
        case Projectile::BONE:
            play( M82::LICHSHOT );
            break;
        case Projectile::ROCK:
            play( M82::HALFSHOT );
            break;
        case Projectile::LIGHTNING:
            play( M82::TITNSHOT );
            break;
        default:
            break;
        }
        break;
    case EventType::HIT:
        if ( event.value > 0 && sounds != nullptr ) {
            play( sounds->wince );
        }
        break;
    case EventType::DEATH:
        if ( sounds != nullptr ) {
            if ( event.flag ) {
                // The last moment of a boss.
                playGreat( M82::MNRDEATH );
                playGreat( sounds->death );
            }
            else {
                play( sounds->death );
            }
        }
        break;
    case EventType::HEAL:
        if ( event.actorId == heroId ) {
            play( M82::CURE );
        }
        break;
    case EventType::EXPLOSION:
        play( getExplosionSound( event.element ) );
        break;
    case EventType::LIGHTNING:
        play( M82::CHAINLTE );
        break;
    case EventType::STATUS:
        switch ( static_cast<Status>( event.value ) ) {
        case Status::STUN:
            play( M82::PARALIZE );
            break;
        case Status::FROZEN:
            play( M82::COLDRAY );
            break;
        case Status::CHARM:
            play( M82::HYPNOTIZ );
            break;
        case Status::FEAR:
        case Status::MARK:
            play( M82::CURSE );
            break;
        default:
            break;
        }
        break;
    case EventType::SPAWN:
        play( M82::SUMNELM );
        break;
    case EventType::PICKUP:
        switch ( static_cast<PickupType>( event.value ) ) {
        case PickupType::GOLD:
            // Coins do not sound like a machine.
            play( world.gold % 3 == 0 ? M82::PICKUP02 : ( world.gold % 3 == 1 ? M82::PICKUP03 : M82::PICKUP06 ) );
            break;
        case PickupType::HEART:
            play( M82::GOODMRLE );
            break;
        case PickupType::OIL:
            play( M82::PICKUP05 );
            break;
        case PickupType::KEY:
            play( M82::PICKUP04 );
            break;
        case PickupType::CHEST:
            play( M82::TREASURE );
            break;
        case PickupType::ARTIFACT:
            playGreat( M82::EXPERNCE );
            break;
        case PickupType::CONSUMABLE:
            play( M82::PICKUP01 );
            break;
        default:
            break;
        }
        break;
    case EventType::DOORS:
        play( M82::DRAWBRG );
        break;
    case EventType::BANNER:
        playGreat( event.flag ? M82::BADLUCK : M82::GOODLUCK );
        break;
    case EventType::WALL_BROKEN:
        // Only a piece of the floor is not so loud.
        play( event.flag ? M82::DIGSOUND : M82::CATSND02 );
        break;
    case EventType::ABILITY:
        play( getAbilitySound( world.heroType ) );
        break;
    case EventType::ROOM_CLEARED:
        playGreat( M82::GOODLUCK );
        break;
    case EventType::TORCH:
        play( event.flag ? M82::FIREBALL : M82::BADLUCK );
        break;
    case EventType::BOSS_APPEARED:
        playGreat( M82::PREBATTL );
        playMusic( world, true );
        break;
    case EventType::SHAKE:
        play( M82::ERTHQUAK );
        break;
    case EventType::NEW_FLOOR:
        play( M82::DIGSOUND );
        break;
    case EventType::HERO_DIED:
        playGreat( M82::BADMRLE );
        break;
    default:
        break;
    }
}

void Dungeon::playFloorMusic( const World & world )
{
    const bool isBoss = std::any_of( world.enemies.begin(), world.enemies.end(), []( const Actor & enemy ) { return enemy.isBoss && enemy.isAlive() && enemy.isAwake; } );
    playMusic( world, isBoss );
}
