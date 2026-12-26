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

#include "dungeon_story_pictures.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "artifact.h"
#include "battle_animation.h"
#include "dungeon_view.h"
#include "dungeon_world.h"
#include "game_assets.h"
#include "icn.h"
#include "image.h"
#include "image_palette.h"
#include "monster.h"
#include "monster_anim.h"
#include "monster_info.h"
#include "translations.h"
#include "ui_text.h"

namespace
{
    using namespace Dungeon;

    constexpr float pi{ 3.14159265F };

    // Red, green and blue. 1 is the brightest color of the screen, but light can be brighter.
    struct Paint
    {
        float r{ 0 };
        float g{ 0 };
        float b{ 0 };
    };

    Paint operator*( const Paint & paint, const float value )
    {
        return { paint.r * value, paint.g * value, paint.b * value };
    }

    Paint operator*( const Paint & left, const Paint & right )
    {
        return { left.r * right.r, left.g * right.g, left.b * right.b };
    }

    Paint operator+( const Paint & left, const Paint & right )
    {
        return { left.r + right.r, left.g + right.g, left.b + right.b };
    }

    Paint mix( const Paint & from, const Paint & to, const float part )
    {
        return from * ( 1 - part ) + to * part;
    }

    constexpr Paint white{ 1, 1, 1 };
    constexpr Paint gold{ 1.0F, 0.74F, 0.24F };
    constexpr Paint candle{ 1.0F, 0.62F, 0.28F };
    constexpr Paint violet{ 0.62F, 0.36F, 1.0F };

    // It goes from 0 to 1 while the time goes between two moments.
    float getProgress( const float time, const float from, const float to )
    {
        const float part = std::clamp( ( time - from ) / ( to - from ), 0.0F, 1.0F );
        return part * part * ( 3 - 2 * part );
    }

    float getHash( const int32_t value )
    {
        uint32_t hash = static_cast<uint32_t>( value ) * 0x9E3779B1U;
        hash ^= hash >> 15U;
        hash *= 0x85EBCA77U;
        hash ^= hash >> 13U;
        return static_cast<float>( hash % 10007U ) / 10007.0F;
    }

    const std::array<Paint, 256> & getPalette()
    {
        static const std::array<Paint, 256> palette = []() {
            const std::array<fheroes2::RGB, fheroes2::paletteSize> colors = fheroes2::getNormalizedRGBGamePalette();
            std::array<Paint, 256> result;
            for ( size_t i = 0; i < result.size(); ++i ) {
                result[i] = { static_cast<float>( colors[i].r ) / 255.0F, static_cast<float>( colors[i].g ) / 255.0F, static_cast<float>( colors[i].b ) / 255.0F };
            }
            return result;
        }();
        return palette;
    }

    // A small picture with big pixels. Things on it have their own colors and are visible only in the light of lamps, all other light is added after that.
    class Stage
    {
    public:
        struct Lamp
        {
            float x{ 0 };
            float y{ 0 };
            float radius{ 100 };
            Paint color;
        };

        int32_t width{ 0 };
        int32_t height{ 0 };
        Paint ambient;
        std::vector<Lamp> lamps;

        void begin( const int32_t newWidth, const int32_t newHeight, const Paint & newAmbient )
        {
            width = newWidth;
            height = newHeight;
            ambient = newAmbient;
            lamps.clear();

            const size_t size = static_cast<size_t>( width ) * static_cast<size_t>( height );
            _surface.assign( size, {} );
            _shine.assign( size, {} );
        }

        bool isInside( const int32_t x, const int32_t y ) const
        {
            return x >= 0 && y >= 0 && x < width && y < height;
        }

        // Covers everything that was there.
        void put( const int32_t x, const int32_t y, const Paint & color )
        {
            if ( isInside( x, y ) ) {
                _surface[_getIndex( x, y )] = color;
                _shine[_getIndex( x, y )] = {};
            }
        }

        // The same but it is visible in the dark.
        void putBright( const int32_t x, const int32_t y, const Paint & color )
        {
            if ( isInside( x, y ) ) {
                _surface[_getIndex( x, y )] = {};
                _shine[_getIndex( x, y )] = color;
            }
        }

        void addLight( const int32_t x, const int32_t y, const Paint & color )
        {
            if ( isInside( x, y ) ) {
                Paint & shine = _shine[_getIndex( x, y )];
                shine = shine + color;
            }
        }

        void darken( const int32_t x, const int32_t y, const float part )
        {
            if ( isInside( x, y ) ) {
                _surface[_getIndex( x, y )] = _surface[_getIndex( x, y )] * part;
                _shine[_getIndex( x, y )] = _shine[_getIndex( x, y )] * part;
            }
        }

        void fill( const int32_t x, const int32_t y, const int32_t areaWidth, const int32_t areaHeight, const Paint & color )
        {
            for ( int32_t row = std::max( y, 0 ); row < std::min( y + areaHeight, height ); ++row ) {
                for ( int32_t column = std::max( x, 0 ); column < std::min( x + areaWidth, width ); ++column ) {
                    put( column, row, color );
                }
            }
        }

        void addGlow( const float x, const float y, const float radius, const Paint & color )
        {
            for ( int32_t row = static_cast<int32_t>( y - radius ); row <= static_cast<int32_t>( y + radius ); ++row ) {
                for ( int32_t column = static_cast<int32_t>( x - radius ); column <= static_cast<int32_t>( x + radius ); ++column ) {
                    const float distance = std::hypot( static_cast<float>( column ) - x, static_cast<float>( row ) - y ) / radius;
                    if ( distance < 1 ) {
                        addLight( column, row, color * ( ( 1 - distance ) * ( 1 - distance ) ) );
                    }
                }
            }
        }

        // 'brightness' is the part of colors which does not depend on lamps.
        void drawImage( const fheroes2::Image & image, const int32_t x, const int32_t y, const int32_t scale = 1, const bool isFlipped = false,
                        const Paint & tint = white, const float brightness = 0 )
        {
            if ( image.empty() ) {
                return;
            }

            const std::array<Paint, 256> & palette = getPalette();
            const uint8_t * pixels = image.image();
            const uint8_t * transforms = image.singleLayer() ? nullptr : image.transform();

            for ( int32_t row = 0; row < image.height() * scale; ++row ) {
                if ( y + row < 0 || y + row >= height ) {
                    continue;
                }
                for ( int32_t column = 0; column < image.width() * scale; ++column ) {
                    const int32_t left = x + column;
                    if ( left < 0 || left >= width ) {
                        continue;
                    }
                    const int32_t sourceX = isFlipped ? image.width() - 1 - column / scale : column / scale;
                    const size_t source = static_cast<size_t>( row / scale * image.width() + sourceX );
                    const uint8_t transform = transforms == nullptr ? uint8_t{ 0 } : transforms[source];
                    if ( transform == 0 ) {
                        const Paint color = palette[pixels[source]] * tint;
                        put( left, y + row, color * ( 1 - brightness ) );
                        if ( brightness > 0 ) {
                            addLight( left, y + row, color * brightness );
                        }
                    }
                    else if ( transform > 1 ) {
                        darken( left, y + row, 0.62F );
                    }
                }
            }
        }

        // A burning flame, the position is the middle of its bottom line.
        void drawFlame( const float x, const float y, const float flameHeight, const float time, const float phase )
        {
            const float seconds = time / 1000 + phase * 1.7F;
            const float tip = flameHeight * ( 0.82F + 0.12F * std::sin( seconds * 7.3F ) + 0.06F * std::sin( seconds * 12.1F ) );
            const int32_t half = static_cast<int32_t>( flameHeight * 0.4F ) + 1;

            for ( int32_t row = 0; row < static_cast<int32_t>( tip ); ++row ) {
                const float level = ( static_cast<float>( row ) + 0.5F ) / tip;
                const float side = flameHeight * 0.31F * std::sin( pi * std::pow( level * 0.86F + 0.14F, 0.62F ) );
                const float shift = flameHeight * 0.13F * level * ( std::sin( level * 5 - seconds * 9 ) + 0.5F * std::sin( level * 9 - seconds * 14 + 2 ) );
                for ( int32_t column = -half; column <= half; ++column ) {
                    const float distance = std::abs( static_cast<float>( column ) - shift ) / std::max( side, 0.01F );
                    if ( distance >= 1 ) {
                        continue;
                    }
                    const float heat = ( 1 - std::pow( distance, 1.6F ) ) * ( 1.1F - 0.85F * level );
                    const Paint color = heat < 0.3F ? mix( { 0.75F, 0.14F, 0.03F }, { 1, 0.42F, 0.06F }, heat / 0.3F )
                                                    : mix( { 1, 0.42F, 0.06F }, { 1, 0.96F, 0.68F }, std::min( ( heat - 0.3F ) / 0.5F, 1.0F ) );
                    putBright( static_cast<int32_t>( x ) + column, static_cast<int32_t>( y ) - row, color );
                }
            }
        }

        // Small lights fly up from a line and go out.
        void drawSparks( const float x, const float y, const float areaWidth, const float areaHeight, const int32_t count, const float time, const float period,
                         const Paint & color, const int32_t seed )
        {
            for ( int32_t i = 0; i < count; ++i ) {
                const float cycle = time / period + getHash( seed + i * 7 );
                const float phase = cycle - std::floor( cycle );
                const float start = getHash( seed + i * 13 + static_cast<int32_t>( cycle ) * 101 ) - 0.5F;
                const float left = x + start * areaWidth + 3 * std::sin( phase * 7 + static_cast<float>( i ) );
                const float power = std::min( phase * 8, 1.0F ) * ( 1 - phase );
                addLight( static_cast<int32_t>( left ), static_cast<int32_t>( y - phase * areaHeight ), color * power );
                if ( i % 3 == 0 ) {
                    addLight( static_cast<int32_t>( left ) + 1, static_cast<int32_t>( y - phase * areaHeight ), color * power );
                }
            }
        }

        // A ring that lies on the floor.
        void drawRing( const float x, const float y, const float radius, const float power, const float time )
        {
            const float radiusY = radius * 0.3F;
            for ( int32_t row = static_cast<int32_t>( -radiusY - 8 ); row <= static_cast<int32_t>( radiusY + 8 ); ++row ) {
                for ( int32_t column = static_cast<int32_t>( -radius - 14 ); column <= static_cast<int32_t>( radius + 14 ); ++column ) {
                    const float partX = static_cast<float>( column ) / radius;
                    const float partY = static_cast<float>( row ) / radiusY;
                    const float place = std::hypot( partX, partY );
                    const float distance = std::abs( place - 1 ) * radius * 0.55F;
                    const float angle = std::atan2( partY, partX );
                    const float light = 0.72F + 0.28F * std::sin( angle * 2 - time * 0.004F );
                    const int32_t left = static_cast<int32_t>( x ) + column;
                    const int32_t top = static_cast<int32_t>( y ) + row;
                    if ( distance < 1.5F ) {
                        addLight( left, top, mix( gold, { 1, 0.95F, 0.7F }, std::max( light - 0.75F, 0.0F ) * 3 ) * ( power * light ) );
                    }
                    else if ( distance < 9 ) {
                        const float glow = 1 - distance / 9;
                        addLight( left, top, gold * ( 0.34F * power * light * glow * glow ) );
                    }
                    if ( place < 1 ) {
                        addLight( left, top, gold * ( 0.07F * power ) );
                    }
                }
            }
        }

        // The torch which flies after servants.
        void drawMagicTorch( const float x, const float y, const float power, const float time )
        {
            static const std::array<const char *, 14> shape{ "..KEKEKE..", ".KEOFOFOEK.", ".KOFOFOFOK.", ".KRrRRrRrK.", ".KrRRrRRrK.", "..KVVVvK..", "...KWwK...",
                                                             "...KWwK...", "...KWwK...",  "...KWwK...",  "...KWwK...",  "...KWwK...",  "...KWwK...", "....KK...." };
            if ( power <= 0 ) {
                return;
            }

            const float bottom = y + 2 * std::sin( time * 0.0027F + x );
            for ( size_t row = 0; row < shape.size(); ++row ) {
                for ( int32_t column = 0; shape[row][column] != 0; ++column ) {
                    Paint color;
                    switch ( shape[row][column] ) {
                    case '.':
                        continue;
                    case 'E':
                    case 'R':
                        color = { 0.42F, 0.26F, 0.16F };
                        break;
                    case 'F':
                    case 'O':
                        color = { 1.0F, 0.55F, 0.15F };
                        break;
                    case 'r':
                        color = { 0.3F, 0.17F, 0.1F };
                        break;
                    case 'V':
                        color = violet;
                        break;
                    case 'v':
                        color = violet * 0.6F;
                        break;
                    case 'W':
                        color = { 0.55F, 0.36F, 0.2F };
                        break;
                    case 'w':
                        color = { 0.36F, 0.22F, 0.12F };
                        break;
                    default:
                        color = { 0.09F, 0.05F, 0.05F };
                        break;
                    }
                    putBright( static_cast<int32_t>( x ) - 5 + column, static_cast<int32_t>( bottom ) + static_cast<int32_t>( row ), color * power );
                }
            }
            drawFlame( x, bottom + 2, 20 * power, time, x );
            addGlow( x, bottom - 6, 34, Paint{ 0.5F, 0.25F, 0.1F } * power );
            addGlow( x, bottom + 6, 18, violet * ( 0.3F * power ) );
            lamps.push_back( { x, bottom - 4, 120, candle * ( 1.1F * power ) } );
        }

        // The result is in colors of the screen.
        void finish( std::vector<uint32_t> & picture, const float brightness ) const
        {
            picture.resize( _surface.size() );
            size_t index = 0;
            for ( int32_t y = 0; y < height; ++y ) {
                const float edgeY = std::abs( static_cast<float>( y ) / static_cast<float>( height ) - 0.5F );
                for ( int32_t x = 0; x < width; ++x, ++index ) {
                    Paint light = ambient;
                    for ( const Lamp & lamp : lamps ) {
                        const float distanceX = ( static_cast<float>( x ) - lamp.x ) / lamp.radius;
                        const float distanceY = ( static_cast<float>( y ) - lamp.y ) / lamp.radius;
                        const float distance = distanceX * distanceX + distanceY * distanceY;
                        if ( distance < 1 ) {
                            light = light + lamp.color * ( ( 1 - distance ) * ( 1 - distance ) );
                        }
                    }

                    // Corners are darker.
                    const float edgeX = std::abs( static_cast<float>( x ) / static_cast<float>( width ) - 0.5F );
                    const float corner = 1 - 1.1F * ( edgeX * edgeX + edgeY * edgeY );
                    const Paint color = ( _surface[index] * light + _shine[index] ) * ( brightness * corner );
                    const auto getByte = [x, y]( const float value ) {
                        // Neighbouring pixels are rounded in different directions to hide steps between dark colors.
                        const float shift = static_cast<float>( ( x * 5 + y * 3 ) % 4 ) * 0.25F;
                        return static_cast<uint32_t>( std::min( value * 255 + shift, 255.0F ) );
                    };
                    picture[index] = 0xFF000000U | ( getByte( color.r ) << 16U ) | ( getByte( color.g ) << 8U ) | getByte( color.b );
                }
            }
        }

    private:
        std::vector<Paint> _surface;
        std::vector<Paint> _shine;

        size_t _getIndex( const int32_t x, const int32_t y ) const
        {
            return static_cast<size_t>( y ) * static_cast<size_t>( width ) + static_cast<size_t>( x );
        }
    };

    Paint getPaint( const uint32_t color )
    {
        return { static_cast<float>( ( color >> 16U ) & 0xFFU ) / 255.0F, static_cast<float>( ( color >> 8U ) & 0xFFU ) / 255.0F,
                 static_cast<float>( color & 0xFFU ) / 255.0F };
    }

    // Light of fire is never the same.
    float getFlicker( const float time, const float phase )
    {
        return 0.9F + 0.06F * std::sin( time * 0.011F + phase ) + 0.05F * std::sin( time * 0.023F + phase * 3 );
    }

    int32_t getMonsterFrame( const int32_t monsterId, const Monster_Info::AnimationType type, const float time, const float frameTime, const bool isRepeated = true )
    {
        const AnimationReference reference( monsterId );
        const std::vector<int> & frames = reference.getAnimationVector( type );
        if ( frames.empty() ) {
            const std::vector<int> & usual = reference.getAnimationVector( Monster_Info::STATIC );
            return usual.empty() ? 0 : usual.front();
        }
        const size_t index = static_cast<size_t>( std::max( time, 0.0F ) / frameTime );
        return frames[isRepeated ? index % frames.size() : std::min( index, frames.size() - 1 )];
    }

    // The position is the middle of the feet. All creatures look to the right if they are not flipped.
    void drawMonster( Stage & stage, const int32_t monsterId, const int32_t frame, const int32_t x, const int32_t y, const int32_t scale, const bool isFlipped,
                      const Paint & tint = white, const float brightness = 0 )
    {
        const fheroes2::Sprite & sprite = Assets::getImage( fheroes2::getMonsterData( monsterId ).icnId, static_cast<uint32_t>( std::max( frame, 0 ) ) );
        const int32_t offset = isFlipped ? -sprite.x() - sprite.width() : sprite.x();
        stage.drawImage( sprite, x + offset * scale, y + sprite.y() * scale, scale, isFlipped, tint, brightness );
    }

    void drawStandingMonster( Stage & stage, const int32_t monsterId, const float time, const int32_t x, const int32_t y, const int32_t scale, const bool isFlipped,
                              const Paint & tint = white )
    {
        // It moves from time to time.
        const float phase = getHash( x * 31 + monsterId ) * 3000;
        const float period = 2600 + getHash( x * 17 + monsterId ) * 1800;
        const float moment = std::fmod( time + phase, period );
        drawMonster( stage, monsterId, getMonsterFrame( monsterId, moment < 1300 ? Monster_Info::IDLE : Monster_Info::STATIC, moment, 150, false ), x, y, scale,
                     isFlipped, tint );
    }

    // 0 - stands, 1 - his hand goes up and stays there.
    void drawWarlock( Stage & stage, const int32_t x, const int32_t y, const int32_t scale, const float hand, const float time, const bool isFlipped = false )
    {
        uint32_t frame = 1;
        if ( hand > 0 ) {
            // The spell is ready.
            frame = hand < 0.35F ? 2 : ( hand < 0.7F ? 3 : 4 );
        }
        else if ( std::fmod( time, 5200.0F ) > 4500 ) {
            frame = std::fmod( time, 5200.0F ) > 4850 ? 7 : 5;
        }

        const fheroes2::Sprite & sprite = Assets::getImage( ICN::CMBTCAPW, frame );
        const fheroes2::Sprite & usual = Assets::getImage( ICN::CMBTCAPW, 1 );
        // His feet always stand at the same place.
        const int32_t middle = usual.x() + 20;
        const int32_t offset = isFlipped ? middle - sprite.x() - sprite.width() : sprite.x() - middle;
        const int32_t bottom = usual.y() + usual.height();
        stage.drawImage( sprite, x + offset * scale, y + ( sprite.y() - bottom ) * scale, scale, isFlipped );
    }

    const fheroes2::Image & getArtifactImage( const int32_t artifactId )
    {
        return Assets::getImage( ICN::OBJNARTI, static_cast<uint32_t>( ( artifactId - 1 ) * 2 + 1 ) );
    }

    // An artifact in its own light on a small stone stand. The position is the middle of the bottom of the stand.
    void drawArtifact( Stage & stage, const int32_t artifactId, const int32_t x, const int32_t y, const int32_t scale, const float time )
    {
        const int32_t size = 7 * scale;
        for ( int32_t row = 0; row < 14 * scale; ++row ) {
            const int32_t half = row < 3 * scale || row >= 11 * scale ? size : size - 2 * scale;
            for ( int32_t column = -half; column <= half; ++column ) {
                const float side = 0.75F - 0.3F * static_cast<float>( column + half ) / static_cast<float>( 2 * half + 1 );
                const float line = row % ( 3 * scale ) == 0 ? 0.6F : 1.0F;
                stage.put( x + column, y - 14 * scale + row, Paint{ 0.62F, 0.6F, 0.58F } * ( side * line ) );
            }
        }

        const fheroes2::Image & image = getArtifactImage( artifactId );
        const int32_t bob = static_cast<int32_t>( 2 * std::sin( time * 0.003F + static_cast<float>( x ) ) );
        const float middleY = static_cast<float>( y - 14 * scale - image.height() * scale / 2 - 4 + bob );
        stage.addGlow( static_cast<float>( x ), middleY, static_cast<float>( 24 * scale ), Paint{ 0.32F, 0.25F, 0.1F } );
        stage.drawImage( image, x - image.width() * scale / 2, y - 14 * scale - image.height() * scale - 4 + bob, scale, false, white, 0.55F );
        stage.drawSparks( static_cast<float>( x ), middleY + 8, static_cast<float>( 22 * scale ), static_cast<float>( 24 * scale ), 6, time, 1900, gold, x );
    }

    // Stones of the menu background.
    void drawStones( Stage & stage, const int32_t left, const int32_t top, const int32_t areaWidth, const int32_t areaHeight, const Paint & tint, const int32_t shift )
    {
        const fheroes2::Image & stone = Assets::getImage( ICN::STONEBAK_EVIL, 0 );
        const std::array<Paint, 256> & palette = getPalette();
        for ( int32_t y = 0; y < areaHeight; ++y ) {
            for ( int32_t x = 0; x < areaWidth; ++x ) {
                const size_t source = static_cast<size_t>( ( y + shift ) % stone.height() * stone.width() + ( x + shift * 3 ) % stone.width() );
                stage.put( left + x, top + y, palette[stone.image()[source]] * tint );
            }
        }
    }

    // A wall of big blocks.
    void drawWall( Stage & stage, const int32_t top, const int32_t areaHeight, const Paint & tint, const int32_t shift )
    {
        drawStones( stage, 0, top, stage.width, areaHeight, tint * 1.6F, shift );
        constexpr int32_t blockHeight{ 24 };
        constexpr int32_t blockWidth{ 46 };
        for ( int32_t y = 0; y < areaHeight; ++y ) {
            const int32_t row = y / blockHeight;
            for ( int32_t x = 0; x < stage.width; ++x ) {
                const int32_t place = x + ( row % 2 ) * blockWidth / 2 + shift;
                const float shade = 0.78F + 0.32F * getHash( row * 57 + place / blockWidth + shift );
                const bool isGap = y % blockHeight == 0 || place % blockWidth == 0;
                const bool isLight = y % blockHeight == 1 || place % blockWidth == 1;
                stage.darken( x, top + y, isGap ? 0.35F : ( isLight ? shade * 1.35F : shade ) );
            }
        }
    }

    void drawFloor( Stage & stage, const int32_t top, const int32_t areaHeight, const Paint & tint, const int32_t shift )
    {
        drawStones( stage, 0, top, stage.width, areaHeight, tint * 2.0F, shift );
        const float middle = static_cast<float>( stage.width ) / 2;
        for ( int32_t y = 0; y < areaHeight; ++y ) {
            // Lines between stones go away from the viewer.
            const float depth = 1 + static_cast<float>( y ) / 26.0F;
            for ( int32_t x = 0; x < stage.width; ++x ) {
                const float place = ( static_cast<float>( x ) - middle ) / depth + 2000;
                const bool isGap = std::fmod( place, 38.0F ) < 1 / depth || y == 0 || y == 12 || y == 32;
                if ( isGap ) {
                    stage.darken( x, top + y, 0.45F );
                }
            }
        }
    }

    // A usual torch in a ring on the wall.
    void drawWallTorch( Stage & stage, const int32_t x, const int32_t y, const float time, const float power )
    {
        stage.fill( x - 2, y, 5, 15, { 0.3F, 0.18F, 0.1F } );
        stage.fill( x - 1, y, 1, 15, { 0.5F, 0.32F, 0.18F } );
        stage.fill( x - 4, y, 9, 3, { 0.35F, 0.35F, 0.38F } );
        const float phase = static_cast<float>( x );
        stage.drawFlame( static_cast<float>( x ), static_cast<float>( y ), 24, time, phase );
        const float flicker = getFlicker( time, phase );
        stage.addGlow( static_cast<float>( x ), static_cast<float>( y - 9 ), 44, Paint{ 0.42F, 0.2F, 0.07F } * flicker );
        stage.lamps.push_back( { static_cast<float>( x ), static_cast<float>( y ), 170, candle * ( power * flicker ) } );
        stage.drawSparks( phase, static_cast<float>( y - 12 ), 10, 40, 4, time, 1400, { 1.0F, 0.5F, 0.15F }, x );
    }

    void drawShadow( Stage & stage, const int32_t x, const int32_t y, const int32_t radius )
    {
        for ( int32_t row = -radius / 5; row <= radius / 5; ++row ) {
            const float part = static_cast<float>( row ) * 5 / static_cast<float>( radius );
            const int32_t half = static_cast<int32_t>( static_cast<float>( radius ) * std::sqrt( std::max( 1 - part * part, 0.0F ) ) );
            for ( int32_t column = -half; column <= half; ++column ) {
                stage.darken( x + column, y + row, 0.5F );
            }
        }
    }
}

struct StoryPainter::Data
{
    int32_t servantId{ Monster::PIKEMAN };
    int32_t beastId{ Monster::BLACK_DRAGON };

    Stage stage;
    Stage otherStage;
    std::vector<uint32_t> picture;
    int32_t pictureWidth{ 0 };
    int32_t pictureHeight{ 0 };
    std::vector<uint32_t> otherPicture;

    // A real floor of the dungeon where a soldier walks from one end to the other.
    std::unique_ptr<World> world;
    std::unique_ptr<View> view;
    Frame worldFrame;
    float walkTime{ 0 };
    bool isGoingBack{ false };

    void updateWorld( const float deltaTime );

    void drawHole( const float time );
    void drawFloors( const float time );
    void drawSpell( const float time );
    void drawStudy( Stage & target, const float time, const float hand, const float ring, const bool isServantThere );
    void drawBall( Stage & target, const int32_t x, const int32_t y, const int32_t radius, const uint32_t * source, const int32_t sourceWidth, const int32_t sourceHeight,
                   const float zoom );
    void drawRings( const float time );
    void drawGraves( const float time );
    void drawGoblins( const float time );
    void drawList( const float time );
    void drawFurnace( const float time );
    void drawDoor( const float time, const float openness );
    void drawFace( const float time, const float ring );
    void drawChair( const float time );
};

void StoryPainter::Data::updateWorld( const float deltaTime )
{
    constexpr int32_t frameSize{ 230 };
    constexpr float stepTime{ 230 };

    if ( !world || world->state != RunState::PLAYING || world->depth != 1 ) {
        world = std::make_unique<World>( HeroType::PIKEMAN, 4U );
        // Nobody disturbs him.
        world->enemies.clear();
        world->floor.pickups.clear();
        world->takeEvents();
        view = std::make_unique<View>( *world );
        worldFrame.width = frameSize;
        worldFrame.height = frameSize;
        worldFrame.pixels.assign( static_cast<size_t>( frameSize ) * static_cast<size_t>( frameSize ), 0xFF000000U );
    }

    walkTime += deltaTime;
    if ( walkTime >= stepTime ) {
        walkTime = 0;

        const Pos target = isGoingBack ? world->floor.start : world->floor.stairs;
        const Pos step = world->getStepTowards( world->hero, target );
        if ( step == Pos{} || getDistance( world->hero.pos, target ) <= 2 ) {
            isGoingBack = !isGoingBack;
        }
        else {
            world->act( { ActionType::MOVE, step, 0, false } );
            world->enemies.clear();
            world->hero.hp = world->hero.maxHp;
            world->torch = maxTorch;

            std::vector<Event> events;
            for ( const Event & event : world->takeEvents() ) {
                if ( event.type == EventType::MOVE ) {
                    events.push_back( event );
                }
            }
            view->addEvents( events );
        }
    }

    view->draw( worldFrame, 1, static_cast<double>( deltaTime ) );
}

// The hole is behind the castle, and it is night.
void StoryPainter::Data::drawHole( const float time )
{
    stage.begin( stage.width, stage.height, { 0.16F, 0.21F, 0.40F } );
    const int32_t width = stage.width;
    const int32_t height = stage.height;

    const fheroes2::Image & land = Assets::getImage( ICN::TOWNBKG3, 0 );
    const int32_t landTop = height - land.height();
    const int32_t landLeft = std::min( ( width - land.width() ) / 2, 0 );

    // The sky goes on above the picture of the land.
    for ( int32_t y = 0; y < height; ++y ) {
        const float part = static_cast<float>( y ) / static_cast<float>( height );
        for ( int32_t x = 0; x < width; ++x ) {
            stage.putBright( x, y, mix( { 0.015F, 0.02F, 0.07F }, { 0.10F, 0.13F, 0.28F }, part * 1.5F ) );
        }
    }
    for ( int32_t i = 0; i < 90; ++i ) {
        const float light = 0.5F + 0.4F * std::sin( time * 0.002F * ( 0.5F + getHash( i * 5 ) ) + static_cast<float>( i ) );
        stage.addLight( static_cast<int32_t>( getHash( i ) * static_cast<float>( width ) ),
                        static_cast<int32_t>( getHash( i + 500 ) * static_cast<float>( height ) * 0.4F ), Paint{ 0.75F, 0.8F, 1.0F } * light );
    }

    const int32_t moonX = width * 5 / 6;
    const int32_t moonY = height / 8 + 6;
    stage.addGlow( static_cast<float>( moonX ), static_cast<float>( moonY ), 80, { 0.22F, 0.26F, 0.40F } );
    for ( int32_t y = -13; y <= 13; ++y ) {
        for ( int32_t x = -13; x <= 13; ++x ) {
            if ( x * x + y * y <= 170 ) {
                const float spot = getHash( ( x + 40 ) / 4 * 13 + ( y + 40 ) / 4 * 7 ) > 0.7F ? 0.86F : 1.0F;
                stage.putBright( moonX + x, moonY + y, Paint{ 0.93F, 0.93F, 0.84F } * spot );
            }
        }
    }

    // Only mountains and the ground are taken from the picture, there is no bright evening sky.
    const std::array<Paint, 256> & palette = getPalette();
    for ( int32_t y = 0; y < land.height(); ++y ) {
        for ( int32_t x = 0; x < width; ++x ) {
            const int32_t sourceX = std::clamp( x - landLeft, 0, land.width() - 1 );
            const Paint color = palette[land.image()[y * land.width() + sourceX]];
            const float brightness = color.r * 0.3F + color.g * 0.6F + color.b * 0.1F;
            // Higher parts are the sky if they are bright.
            const bool isSky = y < 100 && brightness > 0.40F - static_cast<float>( y ) * 0.001F;
            const bool isTopOfPicture = y < 26 && ( brightness > 0.16F || landTop > 0 );
            if ( !isSky && !isTopOfPicture ) {
                stage.put( x, landTop + y, color );
            }
        }
    }

    // The castle with light in its windows.
    const fheroes2::Sprite & castle = Assets::getImage( ICN::TWNWCSTL, 0 );
    const int32_t castleX = width * 2 / 5 - castle.width() + 40;
    const int32_t castleY = height - 62 - castle.height();
    stage.drawImage( castle, castleX, castleY );
    stage.lamps.push_back(
        { static_cast<float>( castleX + castle.width() / 2 ), static_cast<float>( castleY + 150 ), 120, Paint{ 0.75F, 0.42F, 0.16F } * getFlicker( time, 1 ) } );
    static const std::array<fheroes2::Point, 5> windows{ { { 151, 58 }, { 157, 58 }, { 66, 66 }, { 150, 78 }, { 230, 66 } } };
    for ( const fheroes2::Point & window : windows ) {
        const float x = static_cast<float>( castleX + window.x );
        const float y = static_cast<float>( castleY + window.y );
        stage.fill( castleX + window.x, castleY + window.y, 3, 6, {} );
        for ( int32_t row = 0; row < 6; ++row ) {
            for ( int32_t column = 0; column < 3; ++column ) {
                stage.putBright( castleX + window.x + column, castleY + window.y + row, Paint{ 1.0F, 0.72F, 0.28F } * getFlicker( time, x ) );
            }
        }
        stage.addGlow( x + 1, y + 3, 16, { 0.30F, 0.17F, 0.05F } );
    }

    // The hole.
    const int32_t holeX = width * 7 / 10;
    const int32_t holeY = height - 34;
    const float pulse = 0.85F + 0.15F * std::sin( time * 0.0021F );
    constexpr int32_t radiusX{ 52 };
    constexpr int32_t radiusY{ 17 };
    for ( int32_t y = -radiusY - 4; y <= radiusY + 4; ++y ) {
        for ( int32_t x = -radiusX - 8; x <= radiusX + 8; ++x ) {
            const float angle = std::atan2( static_cast<float>( y * 3 ), static_cast<float>( x ) );
            const float edge = 1 + 0.06F * std::sin( angle * 5 ) + 0.04F * std::sin( angle * 11 + 1 );
            const float place = std::hypot( static_cast<float>( x ) / radiusX, static_cast<float>( y ) / radiusY ) / edge;
            if ( place < 0.88F ) {
                // Steps go down into the light.
                const float depth = ( static_cast<float>( y ) / radiusY + 1 ) / 2;
                const float step = std::fmod( depth * 7, 1.0F ) < 0.3F ? 0.55F : 1.0F;
                stage.putBright( holeX + x, holeY + y, mix( { 0.55F, 0.24F, 0.06F }, { 1.0F, 0.84F, 0.46F }, depth * 1.1F ) * ( step * pulse ) );
            }
            else if ( place < 1.08F ) {
                stage.put( holeX + x, holeY + y, Paint{ 0.42F, 0.33F, 0.26F } * ( y < 0 ? 0.7F : 1.1F ) );
            }
        }
    }
    // Rays of light from the hole.
    for ( int32_t y = 0; y < 130; ++y ) {
        const float part = static_cast<float>( y ) / 130;
        const int32_t half = static_cast<int32_t>( 44 + 26 * part );
        for ( int32_t x = -half; x <= half; ++x ) {
            const float side = static_cast<float>( x ) / static_cast<float>( half );
            const float ray = 0.6F + 0.4F * std::sin( side * 9 + time * 0.0006F ) * std::sin( side * 17 - time * 0.0004F );
            stage.addLight( holeX + x, holeY - y, Paint{ 0.85F, 0.52F, 0.18F } * ( ( 1 - part ) * ( 1 - part ) * ( 1 - side * side ) * ray * pulse ) );
        }
    }
    stage.lamps.push_back( { static_cast<float>( holeX ), static_cast<float>( holeY - 6 ), 150, Paint{ 1.5F, 0.95F, 0.36F } * pulse } );
    stage.drawSparks( static_cast<float>( holeX ), static_cast<float>( holeY ), 80, 130, 26, time, 3400, { 1.0F, 0.75F, 0.3F }, 77 );

    drawWarlock( stage, holeX + 78, holeY + 14, 1, 0, time, false );
}

// The view goes down through all floors.
void StoryPainter::Data::drawFloors( const float time )
{
    stage.begin( stage.width, stage.height, { 0.10F, 0.10F, 0.13F } );
    const int32_t width = stage.width;
    constexpr int32_t floorHeight{ 122 };
    constexpr int32_t slab{ 14 };

    struct FloorInfo
    {
        Paint tint;
        Paint light;
        int32_t artifacts[2];
        int32_t monsters[2];
    };
    static const std::array<FloorInfo, 6> floors{
        { { { 0.75F, 0.80F, 0.95F }, { 0.8F, 0.6F, 0.4F }, { Artifact::GOLDEN_BOW, Artifact::TELESCOPE }, { Monster::SKELETON, Monster::ZOMBIE } },
          { { 0.70F, 0.84F, 0.90F }, { 0.8F, 0.6F, 0.4F }, { Artifact::POWER_AXE, Artifact::WIZARD_HAT }, { Monster::MUMMY, Monster::GHOST } },
          { { 1.0F, 0.84F, 0.60F }, { 1.0F, 0.65F, 0.35F }, { Artifact::ENDLESS_SACK_GOLD, Artifact::THUNDER_MACE }, { Monster::GOBLIN, Monster::WOLF } },
          { { 1.0F, 0.80F, 0.55F }, { 1.0F, 0.65F, 0.35F }, { Artifact::DRAGON_SWORD, Artifact::FOUR_LEAF_CLOVER }, { Monster::OGRE, Monster::BOAR } },
          { { 1.0F, 0.55F, 0.42F }, { 1.2F, 0.5F, 0.22F }, { Artifact::EVERHOT_LAVA_ROCK, Artifact::ANKH }, { Monster::GARGOYLE, Monster::MINOTAUR } },
          { { 1.0F, 0.42F, 0.34F }, { 1.3F, 0.42F, 0.18F }, { 0, 0 }, { Monster::BLACK_DRAGON, 0 } } } };

    const float way = static_cast<float>( floorHeight * 6 + 30 - stage.height );
    const int32_t shift = static_cast<int32_t>( way * getProgress( time, 900, 9500 ) );

    for ( int32_t i = 0; i < 6; ++i ) {
        const int32_t top = i * floorHeight - shift;
        if ( top > stage.height || top + floorHeight < 0 ) {
            continue;
        }
        const FloorInfo & info = floors[static_cast<size_t>( i )];
        drawWall( stage, top, floorHeight - slab, info.tint * 0.8F, i * 37 );
        drawStones( stage, 0, top + floorHeight - slab, width, slab, info.tint * 2.4F, i * 11 );
        for ( int32_t y = 0; y < slab; ++y ) {
            for ( int32_t x = 0; x < width; ++x ) {
                stage.darken( x, top + floorHeight - slab + y, y == 0 ? 1.3F : 0.8F - 0.04F * static_cast<float>( y ) );
            }
        }

        const int32_t ground = top + floorHeight - slab;
        const int32_t torchX = width * ( i % 2 == 0 ? 1 : 3 ) / 4;
        drawWallTorch( stage, width / 2 + ( i % 2 == 0 ? -20 : 20 ), ground - 78, time, 1.1F );
        stage.lamps.push_back( { static_cast<float>( torchX ), static_cast<float>( ground - 40 ), 150, info.light * 0.75F } );

        if ( i == 5 ) {
            // The last one is hardly visible, but it looks at the viewer.
            stage.lamps.push_back( { static_cast<float>( width / 2 ), static_cast<float>( ground ), 230, { 0.75F, 0.12F, 0.03F } } );
            drawStandingMonster( stage, info.monsters[0], time, width / 2 + 30, ground - 2, 1, true, { 1.6F, 1.6F, 1.6F } );
            stage.drawSparks( static_cast<float>( width / 2 ), static_cast<float>( ground ), static_cast<float>( width ), 100, 40, time, 2600, { 1.0F, 0.35F, 0.08F },
                              5 );
            continue;
        }

        for ( int32_t j = 0; j < 2; ++j ) {
            const int32_t place = j == 0 ? width / 5 : width * 4 / 5;
            const int32_t offset = ( i % 2 == 0 ? 22 : -14 );
            drawArtifact( stage, info.artifacts[j], place + offset, ground, 1, time );
            // They walk around.
            const float walk = std::sin( time * 0.0005F + static_cast<float>( i * 2 + j * 3 ) );
            const bool isLeft = std::cos( time * 0.0005F + static_cast<float>( i * 2 + j * 3 ) ) < 0;
            const int32_t monsterId = info.monsters[j];
            const int32_t x = ( j == 0 ? width * 7 / 20 : width * 13 / 20 ) + static_cast<int32_t>( walk * 34 );
            drawShadow( stage, x, ground - 1, 18 );
            drawMonster( stage, monsterId, getMonsterFrame( monsterId, Monster_Info::MOVING, time, 110 ), x, ground - 2, 1, isLeft );
        }
    }
}

// Rings and torches appear one after another.
void StoryPainter::Data::drawSpell( const float time )
{
    stage.begin( stage.width, stage.height, { 0.13F, 0.12F, 0.20F } );
    const int32_t width = stage.width;
    const int32_t height = stage.height;
    const int32_t ground = height * 3 / 4;

    drawWall( stage, 0, ground, { 0.72F, 0.72F, 0.9F }, 5 );
    drawFloor( stage, ground, height - ground, { 0.6F, 0.6F, 0.75F }, 9 );
    drawWallTorch( stage, width / 9, ground - 118, time, 0.7F );

    static const std::array<int32_t, 4> soldiers{ Monster::PIKEMAN, Monster::ELF, Monster::MAGE, Monster::WOLF };
    const int32_t warlockX = width / 6 + 6;
    const int32_t warlockY = ground + 44;
    const float hand = getProgress( time, 500, 1300 );

    const float palmX = static_cast<float>( warlockX + 62 );
    const float palmY = static_cast<float>( warlockY - 124 );

    const int32_t count = static_cast<int32_t>( soldiers.size() );
    const int32_t firstX = width * 2 / 5;
    const int32_t stepX = ( width - firstX - 48 ) / ( count - 1 );
    for ( int32_t i = 0; i < count; ++i ) {
        const int32_t x = firstX + i * stepX;
        const int32_t y = ground + 24 + ( i % 2 ) * 26;
        const float start = 1300 + 750 * static_cast<float>( i );
        const float power = getProgress( time, start, start + 420 );
        // The ring flares up at first.
        const float flash = std::max( 0.0F, 1 - std::abs( time - start - 330 ) / 420 );

        drawShadow( stage, x, y, 24 );
        if ( power > 0 ) {
            stage.drawRing( static_cast<float>( x ), static_cast<float>( y ), 28 + 18 * flash, power * ( 1 + flash ), time );
            stage.lamps.push_back( { static_cast<float>( x ), static_cast<float>( y ), 90, gold * ( 0.7F * power + flash ) } );
        }
        // They look at the warlock until they do not have their own will.
        const bool isFlipped = power < 0.5F;
        drawMonster( stage, soldiers[static_cast<size_t>( i )],
                     getMonsterFrame( soldiers[static_cast<size_t>( i )], power > 0 && power < 1 ? Monster_Info::WNCE : Monster_Info::STATIC, time - start, 90 ), x, y, 1,
                     isFlipped );
        if ( power > 0 ) {
            stage.drawMagicTorch( static_cast<float>( x + 16 ), static_cast<float>( y - 104 ), power, time );
        }

        // A violet spark flies from his hand to the soldier.
        const float flight = ( time - start + 520 ) / 520;
        if ( flight > 0 && flight < 1 ) {
            for ( int32_t tail = 0; tail < 16; ++tail ) {
                const float part = flight - static_cast<float>( tail ) * 0.018F;
                if ( part < 0 ) {
                    break;
                }
                const float left = palmX + ( static_cast<float>( x ) - palmX ) * part;
                const float top = palmY + ( static_cast<float>( y - 20 ) - palmY ) * part - 46 * std::sin( part * pi );
                stage.addGlow( left, top, 9 - static_cast<float>( tail ) * 0.4F, mix( violet, gold, part ) * ( 0.9F - static_cast<float>( tail ) * 0.05F ) );
            }
        }
    }

    drawShadow( stage, warlockX, warlockY, 46 );
    drawWarlock( stage, warlockX, warlockY, 2, hand, time, true );
    if ( hand > 0.6F && time < 1300 + 750 * static_cast<float>( count ) ) {
        stage.addGlow( palmX, palmY, 40 + 5 * std::sin( time * 0.02F ), violet * 0.9F );
        stage.lamps.push_back( { palmX, palmY, 150, violet * 0.9F } );
        stage.drawSparks( palmX, palmY + 12, 46, 44, 16, time, 700, violet, 3 );
    }
}

void StoryPainter::Data::drawBall( Stage & target, const int32_t x, const int32_t y, const int32_t radius, const uint32_t * source, const int32_t sourceWidth,
                                   const int32_t sourceHeight, const float zoom )
{
    // Its foot.
    for ( int32_t row = 0; row < 10; ++row ) {
        const int32_t half = radius / 3 + std::abs( row - 4 ) * 2;
        for ( int32_t column = -half; column <= half; ++column ) {
            target.put( x + column, y + radius - 3 + row, gold * ( 0.9F - 0.5F * std::abs( static_cast<float>( column - 3 ) ) / static_cast<float>( half ) ) );
        }
    }

    for ( int32_t row = -radius; row <= radius; ++row ) {
        for ( int32_t column = -radius; column <= radius; ++column ) {
            const float partX = static_cast<float>( column ) / static_cast<float>( radius );
            const float partY = static_cast<float>( row ) / static_cast<float>( radius );
            const float place = std::hypot( partX, partY );
            if ( place > 1 ) {
                continue;
            }

            Paint color;
            if ( source != nullptr ) {
                // Things at the edge of the glass are smaller.
                const float lens = zoom * ( 0.72F + 0.28F * place * place );
                const int32_t sourceX = static_cast<int32_t>( ( 0.5F + partX * lens * 0.5F * static_cast<float>( sourceHeight ) / static_cast<float>( sourceWidth ) )
                                                              * static_cast<float>( sourceWidth ) );
                const int32_t sourceY = static_cast<int32_t>( ( 0.5F + partY * lens * 0.5F ) * static_cast<float>( sourceHeight ) );
                if ( sourceX >= 0 && sourceY >= 0 && sourceX < sourceWidth && sourceY < sourceHeight ) {
                    color = getPaint( source[static_cast<size_t>( sourceY * sourceWidth + sourceX )] );
                }
            }

            const float edge = place * place * place * place;
            color = color * ( 1.15F - 0.75F * edge ) + Paint{ 0.16F, 0.24F, 0.48F } * ( 0.25F + 0.9F * edge );
            const float shine = std::max( 0.0F, 1 - std::hypot( partX + 0.42F, partY + 0.48F ) / 0.24F );
            target.putBright( x + column, y + row, color + white * ( 0.75F * shine * shine ) );
        }
    }
    target.addGlow( static_cast<float>( x ), static_cast<float>( y ), static_cast<float>( radius ) * 2.1F, { 0.10F, 0.14F, 0.26F } );
}

// His room upstairs, or the one that looks like it.
void StoryPainter::Data::drawStudy( Stage & target, const float time, const float hand, const float ring, const bool isServantThere )
{
    target.begin( target.width, target.height, isServantThere ? Paint{ 0.13F, 0.12F, 0.13F } : Paint{ 0.20F, 0.17F, 0.18F } );
    const int32_t width = target.width;
    const int32_t height = target.height;
    const int32_t ground = height * 4 / 5;

    drawWall( target, 0, ground, { 1.0F, 0.88F, 0.80F }, 3 );
    drawFloor( target, ground, height - ground, { 0.95F, 0.68F, 0.50F }, 21 );

    // The night outside of the window. The other room is deep under the ground, there are only stones behind the glass.
    const int32_t windowX = width / 9;
    const int32_t windowY = ground - 128;
    for ( int32_t y = -30; y < 46; ++y ) {
        const int32_t half = y < 0 ? static_cast<int32_t>( std::sqrt( std::max( 900.0F - static_cast<float>( y * y ), 0.0F ) ) * 0.8F ) : 24;
        for ( int32_t x = -half - 3; x <= half + 3; ++x ) {
            const bool isFrame = std::abs( x ) > half - 1 || y > 42 || std::abs( x ) <= 1 || y == 6 || y == 7;
            if ( isFrame ) {
                target.put( windowX + x, windowY + y, { 0.42F, 0.26F, 0.15F } );
            }
            else if ( isServantThere ) {
                target.darken( windowX + x, windowY + y, 0.5F );
            }
            else {
                const float star = getHash( ( x + 60 ) * 131 + y + 40 ) > 0.985F ? 0.8F : 0.0F;
                target.putBright( windowX + x, windowY + y, Paint{ 0.05F, 0.08F, 0.20F } + Paint{ 0.8F, 0.85F, 1.0F } * star );
            }
        }
    }

    // The good shelf.
    const int32_t shelfX = width * 7 / 20 + 214;
    const int32_t shelfY = ground - 118;
    static const std::array<int32_t, 4> trophies{ Artifact::WIZARD_HAT, Artifact::GOLDEN_BOW, Artifact::SKULLCAP, Artifact::ENCHANTED_HOURGLASS };
    const int32_t trophyCount = std::clamp( ( width - shelfX - 4 ) / 30, 0, static_cast<int32_t>( trophies.size() ) );
    target.fill( shelfX - 4, shelfY, trophyCount * 30 + 4, 5, { 0.45F, 0.27F, 0.15F } );
    target.fill( shelfX - 4, shelfY + 5, trophyCount * 30 + 4, 2, { 0.18F, 0.10F, 0.06F } );
    target.lamps.push_back( { static_cast<float>( shelfX + 40 ), static_cast<float>( shelfY - 10 ), 110, candle * 0.45F } );
    for ( size_t i = 0; i < static_cast<size_t>( trophyCount ) && !isServantThere; ++i ) {
        const fheroes2::Image & image = getArtifactImage( trophies[i] );
        target.drawImage( image, shelfX + static_cast<int32_t>( i ) * 30 + 14 - image.width() / 2, shelfY - image.height() );
    }

    const int32_t tableX = width * 7 / 20;
    const int32_t tableY = ground - 34;
    const int32_t heroX = tableX + 148;
    const int32_t heroY = ground + 22;

    drawShadow( target, heroX, heroY, 48 );
    if ( ring > 0 || isServantThere ) {
        const float power = isServantThere ? 1.0F : ring;
        target.drawRing( static_cast<float>( heroX ), static_cast<float>( heroY - 1 ), 52, power, time );
        target.lamps.push_back( { static_cast<float>( heroX ), static_cast<float>( heroY ), 150, gold * ( 0.9F * power ) } );
        target.drawSparks( static_cast<float>( heroX ), static_cast<float>( heroY ), 96, 70, 14, time, 2300, gold * power, 41 );
    }
    if ( isServantThere ) {
        drawStandingMonster( target, servantId, time, heroX, heroY, 2, true );
    }
    else {
        drawWarlock( target, heroX, heroY, 2, hand, time );
    }
    if ( ring > 0 || isServantThere ) {
        target.drawMagicTorch( static_cast<float>( heroX + 48 ), static_cast<float>( heroY - 178 ), isServantThere ? 1.0F : getProgress( ring, 0.5F, 1 ), time );
    }

    // The table is in front of him.
    const int32_t tableWidth = 176;
    const int32_t tableLeft = tableX - tableWidth / 2;
    drawShadow( target, tableX, ground + 24, tableWidth / 3 );
    for ( int32_t y = 0; y < 13; ++y ) {
        for ( int32_t x = -y / 2; x < tableWidth + y / 2; ++x ) {
            const float grain = 0.85F + 0.25F * getHash( ( x + 40 ) / 9 * 7 + y * 31 );
            target.put( tableLeft + x, tableY + y, Paint{ 0.52F, 0.32F, 0.18F } * grain );
        }
    }
    target.fill( tableLeft - 6, tableY + 13, tableWidth + 12, 4, { 0.30F, 0.17F, 0.09F } );
    for ( const int32_t leg : { tableLeft + 2, tableLeft + tableWidth - 14 } ) {
        target.fill( leg, tableY + 17, 12, 42, { 0.34F, 0.20F, 0.11F } );
        target.fill( leg, tableY + 17, 3, 42, { 0.48F, 0.30F, 0.17F } );
    }

    // A bowl of soup.
    const int32_t bowlX = tableX + 58;
    for ( int32_t y = 0; y < 9; ++y ) {
        const int32_t half = 13 - y * y / 9;
        for ( int32_t x = -half; x <= half; ++x ) {
            target.put( bowlX + x, tableY - 3 + y, Paint{ 0.72F, 0.68F, 0.62F } * ( 0.95F - 0.025F * static_cast<float>( x + half ) ) );
            if ( y < 2 && std::abs( x ) < half - 2 ) {
                target.put( bowlX + x, tableY - 3 + y, { 0.75F, 0.42F, 0.12F } );
            }
        }
    }
    for ( int32_t i = 0; i < 7; ++i ) {
        const float cycle = time / 2600 + static_cast<float>( i ) / 7;
        const float phase = cycle - std::floor( cycle );
        target.addGlow( static_cast<float>( bowlX ) + 5 * std::sin( phase * 5 + static_cast<float>( i ) ), static_cast<float>( tableY - 6 ) - phase * 34, 4 + 5 * phase,
                        Paint{ 0.34F, 0.33F, 0.32F } * ( ( 1 - phase ) * std::min( phase * 6, 1.0F ) ) );
    }

    // A candle.
    const int32_t candleX = tableLeft + 16;
    target.fill( candleX - 6, tableY + 1, 13, 4, { 0.62F, 0.45F, 0.16F } );
    target.fill( candleX - 3, tableY - 21, 6, 23, { 0.95F, 0.90F, 0.76F } );
    target.fill( candleX + 1, tableY - 21, 2, 23, { 0.68F, 0.60F, 0.46F } );
    target.drawFlame( static_cast<float>( candleX ), static_cast<float>( tableY - 22 ), 15, time, 2 );
    const float flicker = getFlicker( time, 5 );
    target.addGlow( static_cast<float>( candleX ), static_cast<float>( tableY - 28 ), 62, Paint{ 0.42F, 0.24F, 0.09F } * flicker );
    target.lamps.push_back( { static_cast<float>( candleX ), static_cast<float>( tableY - 28 ), 330, candle * ( 1.25F * flicker ) } );
}

void StoryPainter::Data::drawRings( const float time )
{
    stage.begin( stage.width, stage.height, { 0.34F, 0.35F, 0.44F } );
    const int32_t width = stage.width;
    const int32_t ground = stage.height * 3 / 5;
    drawWall( stage, 0, ground, { 0.78F, 0.84F, 1.0F }, 3 );
    drawFloor( stage, ground, stage.height - ground, { 0.66F, 0.70F, 0.82F }, 14 );
    drawWallTorch( stage, width / 2, ground - 92, time, 0.95F );

    static const std::array<int32_t, 3> dead{ Monster::SKELETON, Monster::ZOMBIE, Monster::SKELETON };
    for ( int32_t i = 0; i < 3; ++i ) {
        const int32_t x = width * ( 1 + 2 * i ) / 6 + ( i - 1 ) * 6;
        const int32_t y = ground + 52 + ( i % 2 ) * 20;
        // The stone is burnt where the ring was, and there is a bit of gold left.
        for ( int32_t row = -24; row <= 24; ++row ) {
            for ( int32_t column = -64; column <= 64; ++column ) {
                const float place = std::hypot( static_cast<float>( column ) / 52, static_cast<float>( row ) / 16 );
                const float distance = std::abs( place - 1 );
                if ( distance < 0.2F ) {
                    stage.darken( x + column, y + row, 0.25F + 3 * distance );
                }
            }
        }
        const float power = 0.16F + 0.16F * std::max( 0.0F, std::sin( time * 0.0014F + static_cast<float>( i ) * 2 ) );
        stage.drawRing( static_cast<float>( x ), static_cast<float>( y ), 52, power, time );
        drawStandingMonster( stage, dead[static_cast<size_t>( i )], time, x, y, 2, i == 2 );
    }
}

void StoryPainter::Data::drawGraves( const float time )
{
    stage.begin( stage.width, stage.height, { 0.16F, 0.20F, 0.27F } );
    const int32_t width = stage.width;
    const int32_t height = stage.height;
    const int32_t ground = height / 2;
    drawWall( stage, 0, ground, { 0.72F, 0.82F, 0.95F }, 17 );
    drawFloor( stage, ground, height - ground, { 0.60F, 0.66F, 0.74F }, 2 );
    drawWallTorch( stage, width * 3 / 4, ground - 66, time, 1.15F );

    // Eleven graves in two rows and one more.
    for ( int32_t i = 0; i < 11; ++i ) {
        const bool isFront = i >= 6;
        const fheroes2::Image & stone = Assets::getImage( i % 3 == 1 ? ICN::COBJ0001 : ICN::COBJ0000, 0 );
        const int32_t scale = isFront ? 2 : 1;
        const int32_t x = isFront ? width * ( i - 6 ) / 9 + 10 : width * i / 8 + 22;
        const int32_t y = isFront ? ground + 88 : ground + 24;
        stage.drawImage( stone, x, y - stone.height() * scale, scale, false, { 0.95F, 1.0F, 1.1F } );
    }

    const int32_t graveX = width * 4 / 5;
    const int32_t graveY = ground + 76;
    for ( int32_t y = 0; y < 34; ++y ) {
        const int32_t half = 50 + y / 2;
        for ( int32_t x = -half; x <= half; ++x ) {
            const bool isEdge = y < 3 || y > 30 || std::abs( x ) > half - 5;
            if ( isEdge ) {
                stage.put( graveX + x, graveY + y, Paint{ 0.60F, 0.62F, 0.66F } * ( y > 30 ? 1.25F : 0.8F ) );
            }
            else {
                stage.put( graveX + x, graveY + y, Paint{ 0.12F, 0.11F, 0.12F } * ( 1.2F - static_cast<float>( y ) * 0.03F ) );
            }
        }
    }
    const fheroes2::Image & stone = Assets::getImage( ICN::COBJ0001, 0 );
    stage.drawImage( stone, graveX - stone.width(), graveY - stone.height() * 2 + 4, 2, false, { 1.25F, 1.25F, 1.25F } );
    stage.lamps.push_back( { static_cast<float>( graveX ), static_cast<float>( graveY - 20 ), 110, Paint{ 0.75F, 0.6F, 0.4F } * getFlicker( time, 8 ) } );

    // Fog.
    for ( int32_t i = 0; i < 9; ++i ) {
        const float x = std::fmod( getHash( i ) * 900 + time * ( 0.006F + 0.008F * getHash( i + 9 ) ), static_cast<float>( width + 200 ) ) - 100;
        stage.addGlow( x, static_cast<float>( height ) - 10 - getHash( i + 30 ) * 44, 74, { 0.07F, 0.09F, 0.12F } );
    }
}

void StoryPainter::Data::drawGoblins( const float time )
{
    stage.begin( stage.width, stage.height, { 0.36F, 0.30F, 0.25F } );
    const int32_t width = stage.width;
    const int32_t ground = stage.height * 2 / 3;
    drawWall( stage, 0, ground, { 1.0F, 0.80F, 0.56F }, 29 );
    drawFloor( stage, ground, stage.height - ground, { 0.95F, 0.72F, 0.48F }, 33 );
    drawWallTorch( stage, width * 3 / 8, ground - 106, time, 1.3F );
    drawWallTorch( stage, width * 7 / 8, ground - 106, time, 1.0F );

    static const std::array<int32_t, 3> artifacts{ Artifact::GOLDEN_BOW, Artifact::POWER_AXE, Artifact::ANKH };
    for ( int32_t i = 0; i < 3; ++i ) {
        const int32_t x = width * ( 6 + 17 * i ) / 50;
        const int32_t y = ground + 34;
        if ( i < 2 ) {
            drawArtifact( stage, artifacts[static_cast<size_t>( i )], x, y, 2, time );
            // This one dusts it.
            const int32_t goblinX = x + 46 + static_cast<int32_t>( 3 * std::sin( time * 0.012F + static_cast<float>( i ) ) );
            drawShadow( stage, goblinX, y + 6, 26 );
            drawStandingMonster( stage, Monster::GOBLIN, time + static_cast<float>( i ) * 900, goblinX, y + 6, 2, true );
            stage.drawSparks( static_cast<float>( x + 8 ), static_cast<float>( y - 40 ), 40, 26, 8, time, 900, { 0.35F, 0.32F, 0.28F }, i * 50 );
            continue;
        }

        // Another one brings something new.
        const float way = static_cast<float>( width ) * 0.15F + 70;
        const float walk = std::min( time * 0.05F, way );
        const int32_t goblinX = width + 70 - static_cast<int32_t>( walk );
        drawShadow( stage, goblinX, y + 14, 26 );
        drawMonster( stage, Monster::GOBLIN, getMonsterFrame( Monster::GOBLIN, walk < way ? Monster_Info::MOVING : Monster_Info::STATIC, time, 100 ), goblinX, y + 14, 2,
                     true );
        const fheroes2::Image & image = getArtifactImage( artifacts[2] );
        stage.addGlow( static_cast<float>( goblinX - 6 ), static_cast<float>( y - 86 ), 46, { 0.3F, 0.22F, 0.08F } );
        stage.drawImage( image, goblinX - 6 - image.width(), y - 86 - image.height(), 2, false, white, 0.5F );
    }
}

void StoryPainter::Data::drawList( const float time )
{
    stage.begin( stage.width, stage.height, { 0.24F, 0.19F, 0.15F } );
    const int32_t width = stage.width;
    const int32_t height = stage.height;

    // The top of a table.
    for ( int32_t y = 0; y < height; ++y ) {
        for ( int32_t x = 0; x < width; ++x ) {
            const float grain = 0.75F + 0.35F * getHash( y / 3 * 17 + x / 60 * 5 );
            stage.put( x, y, Paint{ 0.36F, 0.21F, 0.12F } * ( y % 44 < 2 ? 0.35F : grain ) );
        }
    }

    const fheroes2::Image & page = Assets::getImage( ICN::BOOK, 0 );
    const int32_t pageX = width / 2 - page.width() / 2;
    const int32_t pageY = std::max( ( height - page.height() ) / 2, 6 );
    stage.drawImage( page, pageX, pageY, 1, false, { 1.15F, 1.12F, 1.05F } );

    // Lines appear one after another, the last one is written with red ink.
    static const std::array<const char *, 8> notes{ gettext_noop( "Hedda. Greedy." ),
                                                    gettext_noop( "Old Morten. Very greedy." ),
                                                    gettext_noop( "Brasko. Forgot his hat." ),
                                                    gettext_noop( "The twins. Took turns." ),
                                                    gettext_noop( "Ulla. Asked who built it." ),
                                                    gettext_noop( "Ulla. Stopped asking." ),
                                                    gettext_noop( "Fat Pim. Got stuck." ),
                                                    gettext_noop( "The one with the goat." ) };
    const int32_t step = std::min( ( height - pageY - 40 ) / static_cast<int32_t>( notes.size() + 1 ), 25 );
    for ( size_t i = 0; i < notes.size(); ++i ) {
        const bool isLast = i + 1 == notes.size();
        const float power
            = getProgress( time, 300 + 330 * static_cast<float>( i ) + ( isLast ? 900.0F : 0.0F ), 700 + 330 * static_cast<float>( i ) + ( isLast ? 1300.0F : 0.0F ) );
        if ( power <= 0 ) {
            continue;
        }
        const fheroes2::Text text( _( notes[i] ), fheroes2::FontType::smallWhite() );
        fheroes2::Image image( std::max( text.width(), 1 ) + 4, 22 );
        image.reset();
        text.draw( 2, 2, image );
        const Paint ink = isLast ? Paint{ 0.62F, 0.03F, 0.02F } : Paint{ 0.16F, 0.09F, 0.05F };
        const int32_t left = pageX + 26;
        const int32_t top = pageY + 26 + static_cast<int32_t>( i ) * step + ( isLast ? 5 : 0 );
        for ( int32_t y = 0; y < image.height(); ++y ) {
            for ( int32_t x = 0; x < image.width(); ++x ) {
                // The shadow of letters is not needed.
                const size_t index = static_cast<size_t>( y * image.width() + x );
                const Paint color = getPalette()[image.image()[index]];
                if ( image.transform()[index] == 0 && color.r > 0.3F && getHash( static_cast<int32_t>( index ) ) <= power ) {
                    stage.put( left + x, top + y, ink );
                }
            }
        }
    }

    const float flicker = getFlicker( time, 1 );
    stage.lamps.push_back( { static_cast<float>( pageX - 20 ), static_cast<float>( height / 3 ), 340, candle * ( 1.15F * flicker ) } );
    stage.lamps.push_back( { static_cast<float>( width / 2 ), static_cast<float>( height / 2 ), 260, Paint{ 0.4F, 0.36F, 0.3F } } );
    const int32_t candleX = pageX - 44;
    stage.fill( candleX - 9, height / 3 + 40, 20, 5, { 0.62F, 0.45F, 0.16F } );
    stage.fill( candleX - 4, height / 3 + 6, 9, 36, { 0.95F, 0.90F, 0.76F } );
    stage.drawFlame( static_cast<float>( candleX ), static_cast<float>( height / 3 + 4 ), 24, time, 2 );
    stage.addGlow( static_cast<float>( candleX ), static_cast<float>( height / 3 - 4 ), 80, Paint{ 0.42F, 0.24F, 0.09F } * flicker );
}

void StoryPainter::Data::drawFurnace( const float time )
{
    stage.begin( stage.width, stage.height, { 0.17F, 0.10F, 0.09F } );
    const int32_t width = stage.width;
    const int32_t height = stage.height;
    const int32_t ground = height * 3 / 5;
    drawWall( stage, 0, ground, { 1.0F, 0.66F, 0.55F }, 13 );
    drawFloor( stage, ground, height - ground, { 0.9F, 0.60F, 0.50F }, 8 );

    // The mouth of the furnace.
    const int32_t mouthX = width / 4;
    const float flicker = getFlicker( time, 0 );
    for ( int32_t y = 0; y < 96; ++y ) {
        const float part = 1 - static_cast<float>( y ) / 96;
        const int32_t half = static_cast<int32_t>( 58 * std::sqrt( std::max( 1 - part * part, 0.0F ) ) );
        for ( int32_t x = -half - 7; x <= half + 7; ++x ) {
            if ( std::abs( x ) > half || y < 5 ) {
                stage.put( mouthX + x, ground - 96 + y, Paint{ 0.5F, 0.42F, 0.40F } * ( ( x + y ) % 16 < 2 ? 0.4F : 0.8F ) );
                continue;
            }
            const float wave = 0.5F + 0.5F * std::sin( static_cast<float>( x ) * 0.12F + time * 0.004F ) * std::sin( static_cast<float>( y ) * 0.10F - time * 0.006F );
            stage.putBright( mouthX + x, ground - 96 + y, mix( { 0.72F, 0.12F, 0.02F }, { 1.0F, 0.68F, 0.18F }, ( 1 - part ) * 0.7F + wave * 0.35F ) * flicker );
        }
    }
    for ( int32_t i = 0; i < 6; ++i ) {
        stage.drawFlame( static_cast<float>( mouthX - 45 + i * 18 ), static_cast<float>( ground - 1 ), 32 + 16 * getHash( i ), time, static_cast<float>( i ) );
    }
    stage.addGlow( static_cast<float>( mouthX ), static_cast<float>( ground - 40 ), 130, Paint{ 0.5F, 0.18F, 0.04F } * flicker );
    stage.lamps.push_back( { static_cast<float>( mouthX ), static_cast<float>( ground - 30 ), 360, Paint{ 1.6F, 0.66F, 0.22F } * flicker } );
    stage.drawSparks( static_cast<float>( mouthX ), static_cast<float>( ground - 10 ), 130, 150, 34, time, 2200, { 1.0F, 0.5F, 0.12F }, 9 );

    drawStandingMonster( stage, Monster::EARTH_ELEMENT, time, mouthX + 104, ground + 34, 1, true );

    // Rings of all sizes hang on the wall.
    const auto drawHangingRing = [this, time]( const int32_t x, const int32_t y, const float radius, const float heat ) {
        for ( int32_t row = static_cast<int32_t>( -radius - 8 ); row <= static_cast<int32_t>( radius + 8 ); ++row ) {
            for ( int32_t column = static_cast<int32_t>( -radius - 8 ); column <= static_cast<int32_t>( radius + 8 ); ++column ) {
                const float distance = std::abs( std::hypot( static_cast<float>( column ), static_cast<float>( row ) ) - radius );
                if ( distance < 2.2F ) {
                    const float light = 0.75F + 0.25F * std::sin( std::atan2( static_cast<float>( row ), static_cast<float>( column ) ) * 2 + time * 0.002F );
                    stage.put( x + column, y + row, gold * light );
                    stage.addLight( x + column, y + row, mix( gold * 0.25F, { 1.2F, 0.75F, 0.35F }, heat ) * light );
                }
                else if ( heat > 0 && distance < 8 ) {
                    stage.addLight( x + column, y + row, Paint{ 0.9F, 0.36F, 0.08F } * ( heat * ( 1 - distance / 8 ) * 0.5F ) );
                }
            }
        }
    };
    for ( int32_t i = 0; i < 5; ++i ) {
        const int32_t x = width / 2 + 16 + i * std::min( ( width / 2 - 30 ) / 5, 46 );
        const int32_t radius = 6 + i * 2;
        stage.fill( x - 1, ground - 104, 3, 7, { 0.3F, 0.28F, 0.28F } );
        drawHangingRing( x, ground - 98 + radius, static_cast<float>( radius ), 0 );
    }

    // The last one is still warm.
    const int32_t anvilX = width * 3 / 4;
    const int32_t anvilY = ground + 48;
    drawShadow( stage, anvilX, anvilY + 2, 60 );
    for ( int32_t y = 0; y < 38; ++y ) {
        const int32_t half = y < 11 ? 46 - y : ( y < 28 ? 20 : 20 + ( y - 28 ) * 2 );
        stage.fill( anvilX - half, anvilY - 38 + y, half * 2, 1, Paint{ 0.40F, 0.40F, 0.44F } * ( y < 2 ? 1.5F : 0.9F ) );
    }
    const float heat = 0.65F + 0.35F * std::sin( time * 0.002F );
    drawHangingRing( anvilX, anvilY - 38 - 30, 28, heat );
    stage.lamps.push_back( { static_cast<float>( anvilX ), static_cast<float>( anvilY - 66 ), 130, Paint{ 1.0F, 0.5F, 0.16F } * heat } );
    stage.drawSparks( static_cast<float>( anvilX ), static_cast<float>( anvilY - 60 ), 60, 60, 12, time, 1500, gold, 91 );
}

// A small door at the bottom of everything.
void StoryPainter::Data::drawDoor( const float time, const float openness )
{
    stage.begin( stage.width, stage.height, { 0.10F, 0.075F, 0.085F } );
    const int32_t width = stage.width;
    const int32_t height = stage.height;
    const int32_t ground = height * 7 / 10;
    drawWall( stage, 0, ground, { 1.0F, 0.78F, 0.72F }, 23 );
    drawFloor( stage, ground, height - ground, { 0.9F, 0.68F, 0.60F }, 6 );

    const int32_t doorX = width * 3 / 5;
    constexpr int32_t doorWidth{ 58 };
    constexpr int32_t doorHeight{ 96 };
    const float flicker = getFlicker( time, 4 );

    stage.fill( doorX - doorWidth / 2 - 8, ground - doorHeight - 8, doorWidth + 16, doorHeight + 8, { 0.50F, 0.46F, 0.44F } );
    const int32_t openWidth = static_cast<int32_t>( doorWidth * openness * 0.82F );
    for ( int32_t y = 0; y < doorHeight; ++y ) {
        for ( int32_t x = 0; x < doorWidth; ++x ) {
            const int32_t left = doorX - doorWidth / 2 + x;
            const int32_t top = ground - doorHeight + y;
            if ( x >= doorWidth - openWidth ) {
                const float part = static_cast<float>( y ) / doorHeight;
                stage.putBright( left, top, mix( { 0.95F, 0.55F, 0.20F }, { 1.0F, 0.82F, 0.48F }, part ) * flicker );
                continue;
            }
            const int32_t plank = x * doorWidth / std::max( doorWidth - openWidth, 1 );
            const bool isGap = plank % 12 == 0 || x < 2;
            const bool isIron = ( y > 14 && y < 20 ) || ( y > 70 && y < 76 );
            const float grain = 0.85F + 0.25F * getHash( plank / 3 * 11 + y / 13 );
            stage.put( left, top, isIron ? Paint{ 0.24F, 0.24F, 0.27F } : Paint{ 0.40F, 0.24F, 0.13F } * ( isGap ? 0.4F : grain ) );
            if ( y >= doorHeight - 3 ) {
                stage.putBright( left, top, Paint{ 1.0F, 0.70F, 0.32F } * flicker );
            }
        }
    }
    if ( openness < 0.5F ) {
        stage.fill( doorX + 15, ground - 50, 5, 5, { 0.8F, 0.6F, 0.25F } );
    }

    // Light on the floor.
    for ( int32_t y = 0; y < height - ground; ++y ) {
        const float part = static_cast<float>( y ) / static_cast<float>( height - ground );
        const float depth = openness > 0 ? 1.0F : 0.42F;
        if ( part > depth ) {
            break;
        }
        const float spread = static_cast<float>( doorWidth ) / 2 + static_cast<float>( y ) * 0.9F;
        const float middle = static_cast<float>( doorX ) + ( openness > 0 ? static_cast<float>( doorWidth - openWidth ) / 2 : 0.0F );
        for ( int32_t x = static_cast<int32_t>( middle - spread ); x <= static_cast<int32_t>( middle + spread ); ++x ) {
            const float side = std::abs( static_cast<float>( x ) - middle ) / spread;
            const float power = ( 1 - part / depth ) * std::min( ( 1 - side ) * 4, 1.0F ) * ( 0.40F + 0.35F * openness ) * flicker;
            stage.addLight( x, ground + y, Paint{ 0.62F, 0.36F, 0.13F } * power );
        }
    }
    stage.lamps.push_back( { static_cast<float>( doorX ), static_cast<float>( ground - 4 ), 110 + 190 * openness, candle * ( ( 0.8F + 0.7F * openness ) * flicker ) } );

    // The dead beast.
    const int32_t beastX = width / 4;
    const int32_t frame = getMonsterFrame( beastId, Monster_Info::KILL, 100000, 100, false );
    drawMonster( stage, beastId, frame, beastX, ground + 40, 1, false, { 1.3F, 1.3F, 1.3F } );
    stage.lamps.push_back( { static_cast<float>( beastX ), static_cast<float>( ground ), 150, { 0.60F, 0.26F, 0.16F } } );

    // The servant.
    const float walk = openness > 0 ? getProgress( time, 500, 2600 ) : 0;
    const int32_t servantX
        = static_cast<int32_t>( static_cast<float>( width ) * 0.86F + ( static_cast<float>( doorX + 40 ) - static_cast<float>( width ) * 0.86F ) * walk );
    const int32_t servantY = ground + 44 - static_cast<int32_t>( 12 * walk );
    drawShadow( stage, servantX, servantY, 26 );
    stage.drawRing( static_cast<float>( servantX ), static_cast<float>( servantY ), 30, 0.9F, time );
    const bool isWalking = walk > 0 && walk < 1;
    drawMonster( stage, servantId, getMonsterFrame( servantId, isWalking ? Monster_Info::MOVING : Monster_Info::STATIC, time, 100 ), servantX, servantY, 1, true );
    stage.drawMagicTorch( static_cast<float>( servantX + 24 ), static_cast<float>( servantY - 100 ), 1, time );
    stage.drawSparks( static_cast<float>( doorX ), static_cast<float>( ground ), 90, 60, 8, time, 2800, Paint{ 0.8F, 0.5F, 0.2F }, 66 );
}

void StoryPainter::Data::drawFace( const float time, const float ring )
{
    stage.begin( stage.width, stage.height, { 0.10F, 0.09F, 0.12F } );
    const int32_t width = stage.width;
    const int32_t height = stage.height;
    drawWall( stage, 0, height, { 0.55F, 0.5F, 0.6F }, 3 );

    const fheroes2::Image & face = Assets::getImage( ICN::PORT0035, 0 );
    const int32_t scale = 2;
    const int32_t x = ( width - face.width() * scale ) / 2;
    const int32_t y = ( height - face.height() * scale ) / 2;
    const Paint frameColor = gold * 0.7F;
    stage.fill( x - 7, y - 7, face.width() * scale + 14, face.height() * scale + 14, { 0.07F, 0.05F, 0.05F } );
    stage.fill( x - 5, y - 5, face.width() * scale + 10, face.height() * scale + 10, frameColor );
    stage.fill( x - 2, y - 2, face.width() * scale + 4, face.height() * scale + 4, { 0.10F, 0.07F, 0.05F } );
    stage.drawImage( face, x, y, scale );

    const float middleX = static_cast<float>( width ) / 2;
    const float middleY = static_cast<float>( height ) / 2;
    // The candle goes down and the ring lights him from below.
    stage.lamps.push_back( { middleX - 90, middleY + 20, 230, candle * ( ( 1.25F - 0.6F * ring ) * getFlicker( time, 0 ) ) } );
    if ( ring > 0 ) {
        stage.lamps.push_back( { middleX, middleY + 110, 260, gold * ( 1.35F * ring ) } );
        stage.drawRing( middleX, static_cast<float>( y + face.height() * scale + 10 ), 130, ring, time );
        stage.drawSparks( middleX, static_cast<float>( y + face.height() * scale + 10 ), 260, 150, 34, time, 2600, gold * ring, 12 );
    }
}

void StoryPainter::Data::drawChair( const float time )
{
    drawStudy( stage, time, 0, 1, true );
    const int32_t ground = stage.height * 4 / 5;
    const int32_t x = stage.width * 7 / 20 - 6;
    const int32_t y = ground + 30;
    // The chair is pulled out for somebody.
    const Paint wood{ 0.50F, 0.30F, 0.16F };
    stage.fill( x - 26, y - 98, 6, 98, wood );
    stage.fill( x + 18, y - 98, 6, 98, wood );
    stage.fill( x - 26, y - 98, 50, 7, wood * 1.2F );
    stage.fill( x - 20, y - 84, 38, 5, wood * 0.9F );
    stage.fill( x - 20, y - 72, 38, 5, wood * 0.9F );
    stage.fill( x - 29, y - 44, 56, 9, wood * 1.35F );
    stage.fill( x - 27, y - 35, 52, 3, wood * 0.5F );
}

StoryPainter::StoryPainter( const int32_t servantId, const int32_t beastId )
    : _data( std::make_unique<Data>() )
{
    _data->servantId = servantId;
    _data->beastId = beastId;
}

StoryPainter::~StoryPainter() = default;

void StoryPainter::draw( const Scene scene, Frame & frame, const fheroes2::Rect & area, const double time, const double deltaTime, const double brightness )
{
    Data & data = *_data;
    Stage & stage = data.stage;

    // The art is enlarged by a whole number, and there is always enough space for it.
    const int32_t scale = std::max( std::min( area.height / 220, area.width / 380 ), 1 );
    stage.width = std::max( ( area.width + scale - 1 ) / scale, 1 );
    stage.height = std::max( ( area.height + scale - 1 ) / scale, 1 );

    const float now = static_cast<float>( time );
    const auto drawBallOnTable = [&data]( Stage & target, const uint32_t * source, const int32_t width, const int32_t height, const float zoom ) {
        constexpr int32_t radius{ 37 };
        data.drawBall( target, target.width * 7 / 20 + 2, target.height * 4 / 5 - 34 - radius - 2, radius, source, width, height, zoom );
    };

    switch ( scene ) {
    case Scene::HOLE:
        data.drawHole( now );
        break;
    case Scene::FLOORS:
        data.drawFloors( now );
        break;
    case Scene::SPELL:
        data.drawSpell( now );
        break;
    case Scene::STUDY:
        data.updateWorld( static_cast<float>( deltaTime ) );
        data.drawStudy( stage, now, 0, 0, false );
        drawBallOnTable( stage, data.worldFrame.pixels.data(), data.worldFrame.width, data.worldFrame.height, 1 );
        break;
    case Scene::BURNT_RINGS:
        data.drawRings( now );
        break;
    case Scene::GRAVES:
        data.drawGraves( now );
        break;
    case Scene::GOBLINS:
        data.drawGoblins( now );
        break;
    case Scene::LIST:
        data.drawList( now );
        break;
    case Scene::FURNACE:
        data.drawFurnace( now );
        break;
    case Scene::DOOR:
        data.drawDoor( now, 0 );
        break;
    case Scene::OPEN_DOOR:
        data.drawDoor( now, getProgress( now, 200, 1300 ) );
        break;
    case Scene::SAME_STUDY:
    case Scene::CHAIR: {
        // The warlock is visible in the ball, he raises his hand.
        Stage & other = data.otherStage;
        other.width = 420;
        other.height = 250;
        const float hand = scene == Scene::CHAIR ? 0.0F : getProgress( now, 2600, 3300 ) * ( 1 - getProgress( now, 6400, 6900 ) );
        data.drawStudy( other, now, hand, 0, false );
        drawBallOnTable( other, nullptr, 1, 1, 1 );
        other.finish( data.otherPicture, 1.15F );
        if ( scene == Scene::CHAIR ) {
            data.drawChair( now );
        }
        else {
            data.drawStudy( stage, now, 0, 1, true );
        }
        drawBallOnTable( stage, data.otherPicture.data(), other.width, other.height, 1.05F );
        break;
    }
    case Scene::LAST_RING: {
        data.drawStudy( stage, now, 0, getProgress( now, 1500, 3400 ), false );
        // He sees himself who sees himself.
        const bool isSameSize = data.pictureWidth == stage.width && data.pictureHeight == stage.height;
        drawBallOnTable( stage, isSameSize ? data.picture.data() : nullptr, stage.width, stage.height, 1.05F );
        break;
    }
    case Scene::FACE:
        data.drawFace( now, 0 );
        break;
    case Scene::FACE_WITH_RING:
        data.drawFace( now, getProgress( now, 0, 900 ) );
        break;
    default:
        break;
    }

    stage.finish( data.picture, 1 );
    data.pictureWidth = stage.width;
    data.pictureHeight = stage.height;

    const uint32_t power = static_cast<uint32_t>( std::clamp( brightness, 0.0, 1.0 ) * 256 );
    for ( int32_t y = 0; y < area.height && area.y + y < frame.height; ++y ) {
        const uint32_t * in = data.picture.data() + static_cast<ptrdiff_t>( y / scale ) * stage.width;
        uint32_t * out = frame.pixels.data() + static_cast<ptrdiff_t>( area.y + y ) * frame.width + area.x;
        for ( int32_t x = 0; x < area.width && area.x + x < frame.width; ++x, ++out ) {
            const uint32_t color = in[x / scale];
            // Red with blue and green are multiplied separately.
            *out = 0xFF000000U | ( ( ( ( color & 0xFF00FFU ) * power ) >> 8U ) & 0xFF00FFU ) | ( ( ( ( color & 0xFF00U ) * power ) >> 8U ) & 0xFF00U );
        }
    }
}
