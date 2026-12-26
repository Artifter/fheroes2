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
#include <array>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <utility>

#include "battle_animation.h"
#include "dungeon_items.h"
#include "dungeon_menu.h"
#include "game_assets.h"
#include "icn.h"
#include "image.h"
#include "image_palette.h"
#include "monster.h"
#include "monster_anim.h"
#include "monster_info.h"
#include "translations.h"
#include "ui_text.h"

// The whole picture is made in true colors and is converted to the palette of the game only at the very end, with an ordered dithering. It makes possible to have
// real light: every pixel of the scene is multiplied by the color of the light, and the floor and walls have relief which reacts to the direction to the flame.
//
// Order of drawing: stone (prepared in advance) -> water, spikes, shadows -> light -> marks of attacks -> things and creatures (each has its own light) from top to
// bottom -> flames, projectiles and particles -> conversion to the palette -> texts.
namespace Dungeon
{
    namespace
    {
        constexpr int32_t tileSize{ 48 };
        // Walls are seen from above and from the front: the dark top is moved up by 'wallLift' pixels, the front face takes the rest of the tile.
        constexpr int32_t wallLift{ 14 };
        constexpr int32_t wallFaceTop{ 10 };
        constexpr int32_t wallFaceHeight{ tileSize - wallFaceTop };

        // The light is calculated for every 8th pixel and is interpolated between them.
        constexpr int32_t lightShift{ 3 };
        constexpr int32_t lightStep{ 1 << lightShift };

        // The number of tiles in the repeated pattern of stones.
        constexpr int32_t patternTiles{ 8 };
        constexpr int32_t patternSize{ patternTiles * tileSize };

        constexpr double pi{ 3.14159265358979 };

        // ------------------------------------------------------------ Colors

        // Colors are 0xNNRRGGBB where NN is the slope of the surface: 4 bits for horizontal and 4 bits for vertical directions, 8 means flat.
        using Color = uint32_t;

        constexpr uint32_t flatSurface{ 0x88000000U };

        constexpr Color makeColor( const int32_t red, const int32_t green, const int32_t blue )
        {
            return flatSurface | ( static_cast<uint32_t>( red ) << 16U ) | ( static_cast<uint32_t>( green ) << 8U ) | static_cast<uint32_t>( blue );
        }

        constexpr int32_t getRed( const Color color )
        {
            return static_cast<int32_t>( ( color >> 16U ) & 255U );
        }

        constexpr int32_t getGreen( const Color color )
        {
            return static_cast<int32_t>( ( color >> 8U ) & 255U );
        }

        constexpr int32_t getBlue( const Color color )
        {
            return static_cast<int32_t>( color & 255U );
        }

        struct Rgb
        {
            float r{ 0 };
            float g{ 0 };
            float b{ 0 };

            Rgb operator+( const Rgb & other ) const
            {
                return { r + other.r, g + other.g, b + other.b };
            }

            Rgb operator*( const float value ) const
            {
                return { r * value, g * value, b * value };
            }
        };

        Rgb mix( const Rgb & first, const Rgb & second, const float value )
        {
            return first * ( 1.0F - value ) + second * value;
        }

        Color toColor( const Rgb & rgb )
        {
            return makeColor( std::clamp( static_cast<int32_t>( rgb.r ), 0, 255 ), std::clamp( static_cast<int32_t>( rgb.g ), 0, 255 ),
                              std::clamp( static_cast<int32_t>( rgb.b ), 0, 255 ) );
        }

        // Moves the color in the direction of another one, the value is 0 .. 256. The slope is kept.
        Color blend( const Color from, const Color to, const uint32_t value )
        {
            const uint32_t redBlue = ( ( from & 0xFF00FFU ) * ( 256U - value ) + ( to & 0xFF00FFU ) * value ) >> 8U;
            const uint32_t green = ( ( from & 0x00FF00U ) * ( 256U - value ) + ( to & 0x00FF00U ) * value ) >> 8U;
            return ( from & 0xFF000000U ) | ( redBlue & 0xFF00FFU ) | ( green & 0x00FF00U );
        }

        // Adds light to the color, the value is 0 .. 256.
        Color addLight( const Color from, const Color light, const uint32_t value )
        {
            const uint32_t red = std::min( ( ( from >> 16U ) & 255U ) + ( ( ( light >> 16U ) & 255U ) * value >> 8U ), 255U );
            const uint32_t green = std::min( ( ( from >> 8U ) & 255U ) + ( ( ( light >> 8U ) & 255U ) * value >> 8U ), 255U );
            const uint32_t blue = std::min( ( from & 255U ) + ( ( light & 255U ) * value >> 8U ), 255U );
            return ( from & 0xFF000000U ) | ( red << 16U ) | ( green << 8U ) | blue;
        }

        // Multiplies the color by value / 256.
        Color darken( const Color color, const uint32_t value )
        {
            const uint32_t redBlue = ( ( color & 0xFF00FFU ) * value ) >> 8U;
            const uint32_t green = ( ( color & 0x00FF00U ) * value ) >> 8U;
            return ( color & 0xFF000000U ) | ( redBlue & 0xFF00FFU ) | ( green & 0x00FF00U );
        }

        // The palette of the game as true colors and the table for the opposite conversion.
        struct PaletteTables
        {
            std::array<Color, 256> colors{};
            // 6 bits per channel.
            std::vector<uint8_t> nearest;

            PaletteTables()
            {
                const std::array<fheroes2::RGB, fheroes2::paletteSize> palette = fheroes2::getNormalizedRGBGamePalette();

                struct Lab
                {
                    float l{ 0 };
                    float a{ 0 };
                    float b{ 0 };
                };

                const auto toLab = []( const float red, const float green, const float blue ) {
                    const auto toLinear = []( const float value ) { return std::pow( value / 255.0F, 2.2F ); };
                    const float r = toLinear( red );
                    const float g = toLinear( green );
                    const float b = toLinear( blue );
                    const float l = std::cbrt( 0.4122F * r + 0.5363F * g + 0.0514F * b );
                    const float m = std::cbrt( 0.2119F * r + 0.6807F * g + 0.1074F * b );
                    const float s = std::cbrt( 0.0883F * r + 0.2817F * g + 0.6300F * b );
                    // Differences of colors are more noticeable than differences of brightness on small dithered areas.
                    return Lab{ 0.2104F * l + 0.7936F * m - 0.0040F * s, 1.25F * ( 1.9780F * l - 2.4286F * m + 0.4506F * s ),
                                1.25F * ( 0.0259F * l + 0.7828F * m - 0.8087F * s ) };
                };

                std::vector<uint8_t> ids;
                std::vector<Lab> labs;

                for ( size_t i = 0; i < palette.size(); ++i ) {
                    colors[i] = makeColor( palette[i].r, palette[i].g, palette[i].b );

                    // Do not use technical colors and colors that are changed by the animation of the palette.
                    if ( ( i >= 10 && i < 214 ) || ( i >= 242 && i < 246 ) ) {
                        ids.push_back( static_cast<uint8_t>( i ) );
                        labs.push_back( toLab( palette[i].r, palette[i].g, palette[i].b ) );
                    }
                }

                nearest.resize( 64 * 64 * 64 );

                // Colors are similar for neighbouring values so it is enough to know the gamma for 64 values.
                for ( int32_t r = 0; r < 64; ++r ) {
                    for ( int32_t g = 0; g < 64; ++g ) {
                        for ( int32_t b = 0; b < 64; ++b ) {
                            const Lab lab = toLab( static_cast<float>( r * 4 + 2 ), static_cast<float>( g * 4 + 2 ), static_cast<float>( b * 4 + 2 ) );

                            float best = 1000000.0F;
                            uint8_t bestId = 0;
                            for ( size_t i = 0; i < labs.size(); ++i ) {
                                const float dl = labs[i].l - lab.l;
                                const float da = labs[i].a - lab.a;
                                const float db = labs[i].b - lab.b;
                                const float distance = dl * dl + da * da + db * db;
                                if ( distance < best ) {
                                    best = distance;
                                    bestId = ids[i];
                                }
                            }

                            nearest[static_cast<size_t>( r * 4096 + g * 64 + b )] = bestId;
                        }
                    }
                }

                nearest[0] = 0;
            }
        };

        const PaletteTables & getPalette()
        {
            static const PaletteTables tables;
            return tables;
        }

        // ------------------------------------------------------------ Random values

        uint32_t getHash( const int32_t x, const int32_t y, const int32_t seed )
        {
            uint32_t value = static_cast<uint32_t>( x ) * 0x9E3779B1U + static_cast<uint32_t>( y ) * 0x85EBCA77U + static_cast<uint32_t>( seed ) * 0xC2B2AE3DU;
            value ^= value >> 15U;
            value *= 0x2C1B3C6DU;
            value ^= value >> 12U;
            value *= 0x297A2D39U;
            value ^= value >> 15U;
            return value;
        }

        // 0 .. 1
        float getNoise( const int32_t x, const int32_t y, const int32_t seed )
        {
            return static_cast<float>( getHash( x, y, seed ) & 0xFFFFU ) / 65535.0F;
        }

        // Smooth noise which is repeated after 'period' cells.
        float getSmoothNoise( const float x, const float y, const int32_t period, const int32_t seed )
        {
            const int32_t left = static_cast<int32_t>( std::floor( x ) );
            const int32_t top = static_cast<int32_t>( std::floor( y ) );
            float dx = x - static_cast<float>( left );
            float dy = y - static_cast<float>( top );
            dx = dx * dx * ( 3 - 2 * dx );
            dy = dy * dy * ( 3 - 2 * dy );

            const auto wrap = [period]( const int32_t value ) { return ( ( value % period ) + period ) % period; };
            const float a = getNoise( wrap( left ), wrap( top ), seed );
            const float b = getNoise( wrap( left + 1 ), wrap( top ), seed );
            const float c = getNoise( wrap( left ), wrap( top + 1 ), seed );
            const float d = getNoise( wrap( left + 1 ), wrap( top + 1 ), seed );
            return ( a * ( 1 - dx ) + b * dx ) * ( 1 - dy ) + ( c * ( 1 - dx ) + d * dx ) * dy;
        }

        // Effects do not need to be repeatable, but they must not touch the random generator of the world.
        class EffectRandom
        {
        public:
            uint32_t next()
            {
                _state ^= _state << 13U;
                _state ^= _state >> 17U;
                _state ^= _state << 5U;
                return _state;
            }

            // from .. to
            float get( const float from, const float to )
            {
                return from + ( to - from ) * static_cast<float>( next() & 0xFFFFU ) / 65535.0F;
            }

            int32_t getInt( const int32_t from, const int32_t to )
            {
                return from + static_cast<int32_t>( next() % static_cast<uint32_t>( to - from + 1 ) );
            }

        private:
            uint32_t _state{ 0x12345679U };
        };

        EffectRandom effectRandom;

        // ------------------------------------------------------------ Images

        struct Surface
        {
            int32_t width{ 0 };
            int32_t height{ 0 };
            std::vector<Color> pixels;

            void resize( const int32_t newWidth, const int32_t newHeight )
            {
                width = newWidth;
                height = newHeight;
                pixels.assign( static_cast<size_t>( width ) * static_cast<size_t>( height ), flatSurface );
            }

            Color * getRow( const int32_t y )
            {
                return pixels.data() + static_cast<ptrdiff_t>( y ) * width;
            }

            const Color * getRow( const int32_t y ) const
            {
                return pixels.data() + static_cast<ptrdiff_t>( y ) * width;
            }

            Color & at( const int32_t x, const int32_t y )
            {
                return pixels[static_cast<size_t>( y ) * static_cast<size_t>( width ) + static_cast<size_t>( x )];
            }

            Color get( const int32_t x, const int32_t y ) const
            {
                return pixels[static_cast<size_t>( y ) * static_cast<size_t>( width ) + static_cast<size_t>( x )];
            }

            bool isInside( const int32_t x, const int32_t y ) const
            {
                return x >= 0 && y >= 0 && x < width && y < height;
            }
        };

        // Brightness of an image of the game as a source of natural details of a stone.
        struct Detail
        {
            int32_t width{ 0 };
            int32_t height{ 0 };
            std::vector<float> values;

            Detail( const fheroes2::Image & image, const int32_t top )
            {
                if ( image.empty() || image.height() <= top + 8 || image.width() < 8 ) {
                    width = 8;
                    height = 8;
                    values.assign( 64, 0.0F );
                    return;
                }

                width = image.width();
                height = image.height() - top;
                values.resize( static_cast<size_t>( width ) * static_cast<size_t>( height ) );

                const PaletteTables & palette = getPalette();
                const uint8_t * in = image.image() + static_cast<ptrdiff_t>( top ) * width;
                double sum = 0;
                for ( float & value : values ) {
                    const Color color = palette.colors[*in];
                    value = ( 0.30F * static_cast<float>( getRed( color ) ) + 0.59F * static_cast<float>( getGreen( color ) )
                              + 0.11F * static_cast<float>( getBlue( color ) ) )
                            / 255.0F;
                    sum += static_cast<double>( value );
                    ++in;
                }

                const float average = static_cast<float>( sum / static_cast<double>( values.size() ) );
                float deviation = 0;
                for ( float & value : values ) {
                    value -= average;
                    deviation += std::fabs( value );
                }

                deviation = std::max( deviation / static_cast<float>( values.size() ), 0.001F );
                for ( float & value : values ) {
                    value = std::clamp( value / deviation * 0.25F, -1.0F, 1.0F );
                }
            }

            // -1 .. 1, mirrored at the borders.
            float get( const int32_t x, const int32_t y ) const
            {
                const auto mirror = []( const int32_t value, const int32_t size ) {
                    const int32_t position = ( ( value % ( 2 * size ) ) + 2 * size ) % ( 2 * size );
                    return position < size ? position : 2 * size - 1 - position;
                };

                return values[static_cast<size_t>( mirror( y, height ) ) * static_cast<size_t>( width ) + static_cast<size_t>( mirror( x, width ) )];
            }
        };

        // Three colors for dark, usual and bright parts of a material.
        struct Ramp
        {
            Rgb dark;
            Rgb middle;
            Rgb bright;

            Rgb get( const float value ) const
            {
                return value < 0.5F ? mix( dark, middle, std::max( value, 0.0F ) * 2 ) : mix( middle, bright, std::min( value, 1.2F ) * 2 - 1 );
            }
        };

        // A surface which is being made: height gives the slopes, brightness gives the color.
        struct Relief
        {
            int32_t width{ 0 };
            int32_t height{ 0 };
            std::vector<float> heights;
            std::vector<float> values;
            // 0 - the main ramp of colors, 1 - the second one.
            std::vector<float> mixes;

            Relief( const int32_t reliefWidth, const int32_t reliefHeight )
                : width( reliefWidth )
                , height( reliefHeight )
                , heights( static_cast<size_t>( reliefWidth * reliefHeight ), 0.0F )
                , values( static_cast<size_t>( reliefWidth * reliefHeight ), 0.0F )
                , mixes( static_cast<size_t>( reliefWidth * reliefHeight ), 0.0F )
            {
                // Do nothing.
            }

            size_t getIndex( const int32_t x, const int32_t y ) const
            {
                const int32_t wrappedX = ( ( x % width ) + width ) % width;
                const int32_t wrappedY = ( ( y % height ) + height ) % height;
                return static_cast<size_t>( wrappedY ) * static_cast<size_t>( width ) + static_cast<size_t>( wrappedX );
            }

            Surface build( const Ramp & main, const Ramp & second, const float slope ) const
            {
                Surface surface;
                surface.resize( width, height );

                for ( int32_t y = 0; y < height; ++y ) {
                    for ( int32_t x = 0; x < width; ++x ) {
                        const size_t index = getIndex( x, y );
                        const Rgb rgb = mix( main.get( values[index] ), second.get( values[index] ), mixes[index] );

                        const float slopeX = ( heights[getIndex( x - 1, y )] - heights[getIndex( x + 1, y )] ) * slope;
                        const float slopeY = ( heights[getIndex( x, y - 1 )] - heights[getIndex( x, y + 1 )] ) * slope;
                        const uint32_t normalX = static_cast<uint32_t>( std::clamp( static_cast<int32_t>( std::lround( slopeX ) ), -7, 7 ) + 8 );
                        const uint32_t normalY = static_cast<uint32_t>( std::clamp( static_cast<int32_t>( std::lround( slopeY ) ), -7, 7 ) + 8 );

                        surface.at( x, y ) = ( toColor( rgb ) & 0xFFFFFFU ) | ( normalX << 28U ) | ( normalY << 24U );
                    }
                }

                return surface;
            }
        };

        // ------------------------------------------------------------ Moods of themes

        struct Mood
        {
            Ramp floor;
            Ramp floorSecond;
            Ramp wall;
            Ramp wallSecond;
            Ramp top;
            // Light of places which are explored but are not visible now and of visible places without any light.
            Rgb explored;
            Rgb visible;
            // Light of the torch close to the flame, in the middle and at the end.
            Rgb torchNear;
            Rgb torchMiddle;
            Rgb torchFar;
            Ramp water;
        };

        const Mood & getMood( const Theme theme )
        {
            static const std::array<Mood, 3> moods{ {
                // Crypt: cold gray stone with green moss.
                { { { 26, 28, 34 }, { 104, 106, 112 }, { 186, 186, 184 } },
                  { { 14, 26, 16 }, { 64, 92, 56 }, { 130, 156, 100 } },
                  { { 24, 26, 34 }, { 112, 112, 118 }, { 204, 202, 196 } },
                  { { 12, 26, 14 }, { 58, 88, 48 }, { 124, 152, 90 } },
                  { { 10, 12, 18 }, { 44, 48, 60 }, { 92, 96, 110 } },
                  { 0.13F, 0.17F, 0.27F },
                  { 0.24F, 0.27F, 0.38F },
                  { 1.34F, 1.10F, 0.74F },
                  { 1.08F, 0.80F, 0.50F },
                  { 0.48F, 0.32F, 0.28F },
                  { { 6, 22, 30 }, { 24, 70, 84 }, { 120, 190, 196 } } },
                // Warrens: warm earth, rough rocks and roots.
                { { { 34, 20, 10 }, { 118, 82, 50 }, { 192, 150, 104 } },
                  { { 26, 26, 8 }, { 88, 92, 34 }, { 150, 158, 70 } },
                  { { 28, 18, 12 }, { 112, 84, 58 }, { 200, 166, 122 } },
                  { { 22, 28, 8 }, { 74, 92, 34 }, { 136, 160, 72 } },
                  { { 16, 11, 7 }, { 56, 42, 28 }, { 104, 82, 56 } },
                  { 0.17F, 0.19F, 0.20F },
                  { 0.29F, 0.30F, 0.29F },
                  { 1.32F, 1.12F, 0.76F },
                  { 1.08F, 0.84F, 0.52F },
                  { 0.46F, 0.34F, 0.22F },
                  { { 8, 24, 20 }, { 34, 74, 58 }, { 130, 180, 140 } } },
                // Furnace: black basalt with hot cracks.
                { { { 20, 15, 16 }, { 88, 76, 74 }, { 164, 146, 138 } },
                  { { 60, 8, 4 }, { 150, 40, 14 }, { 236, 140, 50 } },
                  { { 20, 12, 13 }, { 98, 74, 68 }, { 190, 156, 136 } },
                  { { 60, 8, 4 }, { 150, 44, 16 }, { 240, 150, 60 } },
                  { { 12, 8, 9 }, { 48, 36, 36 }, { 98, 78, 74 } },
                  { 0.28F, 0.13F, 0.13F },
                  { 0.42F, 0.24F, 0.21F },
                  { 1.38F, 1.06F, 0.70F },
                  { 1.14F, 0.76F, 0.46F },
                  { 0.60F, 0.28F, 0.18F },
                  { { 18, 18, 26 }, { 58, 58, 80 }, { 160, 150, 160 } } },
            } };

            return moods[static_cast<size_t>( theme )];
        }

        // ------------------------------------------------------------ Creatures

        // Which frames to show, see AnimationReference.
        struct CreatureImages
        {
            int32_t icnId{ 0 };
            bool isWide{ false };
            // Approximate size of the standing creature.
            int32_t width{ 40 };
            int32_t height{ 60 };
            // The horizontal center of the standing creature relative to the origin of the sprite.
            int32_t centerX{ 0 };

            std::vector<int32_t> idle;
            std::vector<std::vector<int32_t>> gestures;
            // One full cycle of the walking animation or of the flight.
            std::vector<int32_t> move;
            // Where the left side of every frame above is, relative to the place of the creature.
            std::vector<int32_t> moveOffsets;
            // Legs are together in these two frames. The creature stands on the middle of a tile at this moment, so it is able to stop there.
            std::array<int32_t, 2> movePoses{ 0, 0 };
            // Frames of the flight are played even if the creature does not move forward.
            bool isMoveInAir{ false };
            // How much lower these frames must be drawn.
            int32_t airDrop{ 0 };
            // The creature turns into something else to fly, so it does it only for long jumps.
            bool isShapeshifter{ false };
            // Up, sideways and down.
            std::array<std::vector<int32_t>, 3> melee;
            std::array<std::vector<int32_t>, 3> shooting;
            std::vector<int32_t> wince;
            std::vector<int32_t> death;
        };

        // Every frame of the original walking animation is shifted in its own way, because it was made for a battlefield. The body would jerk forward and back if these
        // shifts or sizes of images were used here. So the place of every frame is found by comparing the upper parts of the body: it moves evenly, only legs, hands
        // and weapons are different.
        void alignMoveFrames( CreatureImages & images )
        {
            constexpr int32_t maxShift{ 12 };

            struct Part
            {
                // Opaque pixels of the upper part of the body, y is negative above the floor.
                std::vector<fheroes2::Point> points;
                int32_t offset{ 0 };
            };

            const auto getPart = [&images]( const int32_t frame ) {
                const fheroes2::Sprite & sprite = Assets::getImage( images.icnId, static_cast<uint32_t>( frame ) );
                Part part;
                if ( sprite.empty() || sprite.singleLayer() ) {
                    return part;
                }

                int64_t sum = 0;
                for ( int32_t y = 0; y < sprite.height() && sprite.y() + y < -images.height * 42 / 100; ++y ) {
                    for ( int32_t x = 0; x < sprite.width(); ++x ) {
                        if ( sprite.transform()[y * sprite.width() + x] == 0 ) {
                            part.points.emplace_back( x, sprite.y() + y );
                            sum += x;
                        }
                    }
                }
                part.offset = part.points.empty() ? -sprite.width() / 2 : -static_cast<int32_t>( sum / static_cast<int64_t>( part.points.size() ) );
                return part;
            };

            // How many frames have an opaque pixel at every place.
            std::map<std::pair<int32_t, int32_t>, int32_t> body;
            const auto addToBody = [&body]( const Part & part, const int32_t value ) {
                for ( const fheroes2::Point & point : part.points ) {
                    body[{ point.x + part.offset, point.y }] += value;
                }
            };
            const auto getBestOffset = [&body]( const Part & part, const int32_t shift ) {
                int32_t best = part.offset;
                int32_t bestScore = -1;
                for ( int32_t i = 0; i <= 2 * maxShift; ++i ) {
                    // 0, 1, -1, 2, -2...: the smallest shift is preferred.
                    const int32_t offset = part.offset + shift + ( i % 2 == 0 ? -i / 2 : ( i + 1 ) / 2 );
                    int32_t score = 0;
                    for ( const fheroes2::Point & point : part.points ) {
                        const auto iter = body.find( { point.x + offset, point.y } );
                        score += iter == body.end() ? 0 : iter->second;
                    }
                    if ( score > bestScore ) {
                        bestScore = score;
                        best = offset;
                    }
                }
                return best;
            };

            std::vector<Part> parts;
            for ( const int32_t frame : images.move ) {
                parts.push_back( getPart( frame ) );
                addToBody( parts.back(), 1 );
            }

            for ( int32_t i = 0; i < 4; ++i ) {
                for ( Part & part : parts ) {
                    addToBody( part, -1 );
                    part.offset = getBestOffset( part, 0 );
                    addToBody( part, 1 );
                }
            }

            // The body must not move when the creature starts and stops.
            Part standing = getPart( images.idle.front() );
            const int32_t standingOffset = Assets::getImage( images.icnId, static_cast<uint32_t>( images.idle.front() ) ).x() - images.centerX;
            standing.offset = standingOffset;
            const int32_t shift = standingOffset - getBestOffset( standing, 0 );

            images.moveOffsets.clear();
            for ( const Part & part : parts ) {
                images.moveOffsets.push_back( part.offset + shift );
            }
        }

        // Finds frames where legs are together.
        void findMovePoses( CreatureImages & images )
        {
            const int32_t count = static_cast<int32_t>( images.move.size() );

            std::vector<int32_t> spread;
            for ( const int32_t frame : images.move ) {
                const fheroes2::Sprite & sprite = Assets::getImage( images.icnId, static_cast<uint32_t>( frame ) );
                int32_t left = sprite.width();
                int32_t right = 0;
                for ( int32_t y = std::max( -14 - sprite.y(), 0 ); !sprite.singleLayer() && y < sprite.height(); ++y ) {
                    for ( int32_t x = 0; x < sprite.width(); ++x ) {
                        if ( sprite.transform()[y * sprite.width() + x] == 0 ) {
                            left = std::min( left, x );
                            right = std::max( right, x );
                        }
                    }
                }
                spread.push_back( std::max( right - left, 0 ) );
            }

            const int32_t first = static_cast<int32_t>( std::min_element( spread.begin(), spread.end() ) - spread.begin() );

            // The second one is approximately a half of the cycle later.
            int32_t second = first + count / 2;
            for ( int32_t i = first + std::max( count * 3 / 8, 1 ); i <= first + count * 5 / 8; ++i ) {
                if ( spread[static_cast<size_t>( i % count )] < spread[static_cast<size_t>( second % count )] ) {
                    second = i;
                }
            }

            images.movePoses = { first, second % count };
        }

        const CreatureImages & getCreatureImages( const int32_t monsterId )
        {
            static std::map<int32_t, CreatureImages> cache;

            const auto [iter, isNew] = cache.try_emplace( monsterId );
            CreatureImages & images = iter->second;
            if ( !isNew ) {
                return images;
            }

            const fheroes2::MonsterData & data = fheroes2::getMonsterData( monsterId );
            const AnimationReference reference( monsterId );

            images.icnId = data.icnId;
            images.isWide = data.isWide;

            const int32_t count = static_cast<int32_t>( Assets::getImageCount( images.icnId ) );
            const auto getFrames = [&reference, count]( const int state ) {
                std::vector<int32_t> frames;
                for ( const int frame : reference.getAnimationVector( state ) ) {
                    if ( frame >= 0 && frame < count ) {
                        frames.push_back( frame );
                    }
                }
                return frames;
            };

            const auto join = [&getFrames]( const int first, const int second ) {
                std::vector<int32_t> frames = getFrames( first );
                const std::vector<int32_t> end = getFrames( second );
                frames.insert( frames.end(), end.begin(), end.end() );
                return frames;
            };

            images.idle = getFrames( Monster_Info::STATIC );
            if ( images.idle.empty() ) {
                images.idle.push_back( 0 );
            }

            // A gesture is chosen by the engine randomly so ask several times.
            for ( int32_t i = 0; i < 12; ++i ) {
                std::vector<int32_t> frames = getFrames( Monster_Info::IDLE );
                if ( frames.size() > 1 && std::find( images.gestures.begin(), images.gestures.end(), frames ) == images.gestures.end() ) {
                    images.gestures.push_back( std::move( frames ) );
                }
            }

            images.move = getFrames( Monster_Info::MOVING );
            if ( images.move.empty() ) {
                images.move = getFrames( Monster_Info::MOVE_QUICK );
            }

            images.melee = { join( Monster_Info::MELEE_TOP, Monster_Info::MELEE_TOP_END ), join( Monster_Info::MELEE_FRONT, Monster_Info::MELEE_FRONT_END ),
                             join( Monster_Info::MELEE_BOT, Monster_Info::MELEE_BOT_END ) };
            images.shooting = { join( Monster_Info::RANG_TOP, Monster_Info::RANG_TOP_END ), join( Monster_Info::RANG_FRONT, Monster_Info::RANG_FRONT_END ),
                                join( Monster_Info::RANG_BOT, Monster_Info::RANG_BOT_END ) };
            images.wince = getFrames( Monster_Info::WNCE );
            images.death = getFrames( Monster_Info::KILL );

            const fheroes2::Sprite & sprite = Assets::getImage( images.icnId, static_cast<uint32_t>( images.idle.front() ) );
            if ( !sprite.empty() && !sprite.singleLayer() ) {
                const fheroes2::Rect roi = fheroes2::GetActiveROI( sprite );
                images.width = std::max( roi.width, 8 );
                images.height = std::max( -( sprite.y() + roi.y ), 16 );
                images.centerX = sprite.x() + roi.x + roi.width / 2;
            }

            images.isShapeshifter = monsterId == Monster::VAMPIRE || monsterId == Monster::VAMPIRE_LORD;
            images.isMoveInAir = data.isFlying && monsterId != Monster::GHOST;
            if ( images.isMoveInAir ) {
                int32_t bottom = std::numeric_limits<int32_t>::min();
                for ( const int32_t frame : images.move ) {
                    const fheroes2::Sprite & moveSprite = Assets::getImage( images.icnId, static_cast<uint32_t>( frame ) );
                    images.moveOffsets.push_back( moveSprite.x() - images.centerX );
                    bottom = std::max( bottom, moveSprite.y() + moveSprite.height() );
                }
                // Small creatures fly too high above the floor.
                images.airDrop = std::max( -bottom - 5, 0 );
            }
            else if ( !images.move.empty() ) {
                alignMoveFrames( images );
                findMovePoses( images );
            }

            return images;
        }

        struct Waypoint
        {
            float x{ 0 };
            float y{ 0 };
            // See EventType::MOVE.
            int32_t kind{ 0 };
            // The length of this part of the way.
            float length{ 0 };
            float speed{ 0 };
        };

        struct Visual
        {
            Actor actor;

            // The visible place of the creature in pixels of the floor.
            float x{ 0 };
            float y{ 0 };
            // The place where it is going to be.
            float toX{ 0 };
            float toY{ 0 };

            // The way that is not walked yet. The speed is in pixels per millisecond.
            std::vector<Waypoint> path;
            float speed{ 0 };
            float walked{ 0 };
            // How long the creature has been standing.
            double restTime{ 10000 };

            float lungeX{ 0 };
            float lungeY{ 0 };
            double lungeTime{ -1 };

            float recoilX{ 0 };
            float recoilY{ 0 };
            double recoilTime{ -1 };

            double flashTime{ 0 };
            Color flashColor{ makeColor( 255, 255, 255 ) };

            bool isLookingLeft{ false };

            const std::vector<int32_t> * frames{ nullptr };
            double frameTime{ 0 };
            double frameDuration{ 60 };
            double gestureDelay{ 1500 };

            double spawnTime{ -1 };
            double age{ 0 };

            int32_t hp{ 1 };
            int32_t maxHp{ 1 };
            // For the bar which follows the health slowly.
            float shownHp{ 1 };

            double deathTime{ -1 };
        };

        struct Remains
        {
            int32_t monsterId{ 0 };
            int32_t frame{ 0 };
            float x{ 0 };
            float y{ 0 };
            bool isLookingLeft{ false };
            double age{ 0 };
        };

        // ------------------------------------------------------------ Effects

        enum class ParticleKind : uint8_t
        {
            // Glowing: adds light.
            SPARK,
            // Solid: takes the light of the place.
            DUST
        };

        struct Particle
        {
            float x{ 0 };
            float y{ 0 };
            // Height above the floor.
            float z{ 0 };
            float speedX{ 0 };
            float speedY{ 0 };
            float speedZ{ 0 };
            float gravity{ 0 };
            float drag{ 0 };
            float life{ 0 };
            float maxLife{ 1 };
            Color start{ 0 };
            Color end{ 0 };
            int32_t size{ 1 };
            ParticleKind kind{ ParticleKind::SPARK };
        };

        struct Flight
        {
            Projectile kind{ Projectile::ARROW };
            float fromX{ 0 };
            float fromY{ 0 };
            float toX{ 0 };
            float toY{ 0 };
            double time{ 0 };
            double duration{ 1 };
        };

        struct Bolt
        {
            std::vector<fheroes2::Point> points;
            double time{ 0 };
            double duration{ 1 };
            Color color{ 0 };
        };

        struct Animation
        {
            int32_t icnId{ 0 };
            float x{ 0 };
            float y{ 0 };
            double time{ 0 };
            double frameDuration{ 40 };
            int32_t firstFrame{ 0 };
            int32_t frameCount{ 0 };
            bool isGlowing{ true };
            Color tint{ makeColor( 255, 255, 255 ) };
        };

        struct Flash
        {
            float x{ 0 };
            float y{ 0 };
            float radius{ 100 };
            Rgb color;
            double time{ 0 };
            double duration{ 1 };
        };

        struct Wave
        {
            float x{ 0 };
            float y{ 0 };
            float radius{ 60 };
            Color color{ 0 };
            double time{ 0 };
            double duration{ 1 };
        };

        struct Label
        {
            fheroes2::Image image;
            Color color{ 0 };
            float x{ 0 };
            float y{ 0 };
            double time{ 0 };
            double duration{ 700 };
            bool isBig{ false };
        };

        Color getElementColor( const Element element )
        {
            switch ( element ) {
            case Element::FIRE:
                return makeColor( 255, 150, 40 );
            case Element::ICE:
                return makeColor( 150, 235, 255 );
            case Element::LIGHTNING:
                return makeColor( 255, 240, 130 );
            case Element::POISON:
                return makeColor( 130, 220, 70 );
            case Element::HOLY:
                return makeColor( 255, 245, 200 );
            default:
                return makeColor( 255, 255, 255 );
            }
        }

        // ------------------------------------------------------------ Fire

        // Simulation of a flame: heat rises, cools down and is moved by the wind.
        class Flame
        {
        public:
            static constexpr int32_t width{ 40 };
            static constexpr int32_t height{ 56 };

            explicit Flame( const float power )
                : _power( power )
            {
                for ( int32_t i = 0; i < 90; ++i ) {
                    update();
                }
            }

            void update()
            {
                // The source is a thin line at the bottom which is stronger in the middle.
                for ( int32_t x = 0; x < width; ++x ) {
                    const float distance = std::fabs( static_cast<float>( x ) - static_cast<float>( width - 1 ) / 2 ) / ( static_cast<float>( width ) / 2 );
                    const float heat = std::clamp( ( 1.0F - distance * distance * 1.6F ) * _power * effectRandom.get( 0.75F, 1.15F ), 0.0F, 1.0F );
                    _heat[index( x, height - 1 )] = heat;
                    _heat[index( x, height - 2 )] = heat;
                }

                for ( int32_t y = 0; y < height - 2; ++y ) {
                    for ( int32_t x = 0; x < width; ++x ) {
                        const uint32_t random = effectRandom.next();
                        const int32_t shift = static_cast<int32_t>( random & 3U ) - 1;
                        const int32_t sourceX = std::clamp( x + ( shift > 1 ? 0 : shift ), 0, width - 1 );
                        const float below = _heat[index( sourceX, y + 1 )] * 0.62F + _heat[index( x, y + 2 )] * 0.38F;
                        const float cooling = static_cast<float>( ( random >> 8U ) & 255U ) / 255.0F * 0.066F;
                        // Flames become narrow at the top.
                        const float side = std::fabs( static_cast<float>( x ) - static_cast<float>( width - 1 ) / 2 ) / ( static_cast<float>( width ) / 2 );
                        _heat[index( x, y )] = std::max( below - cooling - side * 0.022F, 0.0F );
                    }
                }
            }

            float get( const int32_t x, const int32_t y ) const
            {
                return _heat[index( x, y )];
            }

        private:
            static size_t index( const int32_t x, const int32_t y )
            {
                return static_cast<size_t>( y ) * static_cast<size_t>( width ) + static_cast<size_t>( x );
            }

            float _power{ 1 };
            std::array<float, static_cast<size_t>( width ) * static_cast<size_t>( height )> _heat{};
        };

        // Colors of a flame from cold to hot, the highest byte is opacity.
        std::array<uint32_t, 64> makeFlameColors( const std::array<Rgb, 5> & steps )
        {
            std::array<uint32_t, 64> colors{};
            for ( size_t i = 0; i < colors.size(); ++i ) {
                const float value = static_cast<float>( i ) / 63.0F * 4.0F;
                const size_t step = std::min<size_t>( static_cast<size_t>( value ), 3 );
                const Rgb rgb = mix( steps[step], steps[step + 1], value - static_cast<float>( step ) );
                const uint32_t alpha = static_cast<uint32_t>( std::clamp( ( static_cast<int32_t>( i ) - 7 ) * 14, 0, 255 ) );
                colors[i] = ( toColor( rgb ) & 0xFFFFFFU ) | ( alpha << 24U );
            }
            return colors;
        }

        // ------------------------------------------------------------ Stones

        struct Slab
        {
            float left{ 0 };
            float top{ 0 };
            float right{ 0 };
            float bottom{ 0 };
        };

        // Everything that is needed to draw floor and walls of the current theme.
        struct Stones
        {
            Surface floor;
            Surface top;
            // The height is 'wallFaceHeight'.
            Surface face;
            Surface crackedFace;
            Surface chasm;
        };

        void addCrack( Relief & relief, float x, float y, float angle, const int32_t length, const int32_t seed, const float depth )
        {
            for ( int32_t i = 0; i < length; ++i ) {
                angle += ( getNoise( i, seed, 71 ) - 0.5F ) * 1.3F;
                x += std::cos( angle );
                y += std::sin( angle );

                const size_t index = relief.getIndex( static_cast<int32_t>( std::floor( x ) ), static_cast<int32_t>( std::floor( y ) ) );
                const float power = depth * ( 1.0F - 0.6F * static_cast<float>( i ) / static_cast<float>( length ) );
                relief.values[index] *= 1.0F - 0.75F * power;
                relief.heights[index] -= 1.6F * power;

                if ( i > 5 && getNoise( i, seed, 72 ) > 0.93F ) {
                    addCrack( relief, x, y, angle + ( getNoise( i, seed, 73 ) > 0.5F ? 0.9F : -0.9F ), ( length - i ) / 2, seed * 7 + i, depth * 0.8F );
                }
            }
        }

        // A stone with rough round corners. The position can be outside of the image: the pattern is repeated.
        void addSlab( Relief & relief, const Slab & slab, const Detail & detail, const int32_t seed, const float brightness, const float roughness, const float round,
                      const float bevel )
        {
            const float tone = brightness + ( getNoise( seed, 1, 5 ) - 0.5F ) * 0.15F;
            const int32_t detailX = static_cast<int32_t>( getHash( seed, 2, 5 ) % 640 );
            const int32_t detailY = static_cast<int32_t>( getHash( seed, 3, 5 ) % 480 );
            // Every stone lies a bit differently.
            const float tiltX = ( getNoise( seed, 4, 5 ) - 0.5F ) * 0.05F;
            const float tiltY = ( getNoise( seed, 5, 5 ) - 0.5F ) * 0.05F;

            for ( int32_t y = static_cast<int32_t>( slab.top ); y < static_cast<int32_t>( slab.bottom ); ++y ) {
                for ( int32_t x = static_cast<int32_t>( slab.left ); x < static_cast<int32_t>( slab.right ); ++x ) {
                    const float px = static_cast<float>( x ) + 0.5F;
                    const float py = static_cast<float>( y ) + 0.5F;
                    const float halfWidth = ( slab.right - slab.left ) / 2;
                    const float halfHeight = ( slab.bottom - slab.top ) / 2;
                    const float cornerX = std::max( std::fabs( px - slab.left - halfWidth ) - halfWidth + round, 0.0F );
                    const float cornerY = std::max( std::fabs( py - slab.top - halfHeight ) - halfHeight + round, 0.0F );
                    float distance = round - std::sqrt( cornerX * cornerX + cornerY * cornerY );
                    if ( cornerX <= 0.0F && cornerY <= 0.0F ) {
                        distance = std::min( halfWidth - std::fabs( px - slab.left - halfWidth ), halfHeight - std::fabs( py - slab.top - halfHeight ) );
                    }

                    distance -= ( getSmoothNoise( px / 4, py / 4, patternSize / 4, seed ) - 0.35F ) * roughness;
                    if ( distance <= 0.0F ) {
                        continue;
                    }

                    const size_t index = relief.getIndex( x, y );
                    const float texture = detail.get( detailX + x, detailY + y );
                    const float edge = std::min( distance / bevel, 1.0F );

                    relief.heights[index] = 1.0F + edge * 2.0F + texture * 0.55F + ( px - slab.left ) * tiltX + ( py - slab.top ) * tiltY;
                    relief.values[index] = ( tone + texture * 0.17F ) * ( 0.72F + 0.28F * edge );
                }
            }
        }

        // Stones of random shape: every pixel belongs to the nearest of random points.
        void addRocks( Relief & relief, const Detail & detail, const int32_t cellSize, const int32_t seed, const float brightness, const float gap, const float bevel,
                       const float flatness )
        {
            const int32_t columns = relief.width / cellSize;
            const int32_t rows = std::max( relief.height / cellSize, 1 );
            const float rowSize = static_cast<float>( relief.height ) / static_cast<float>( rows );

            for ( int32_t y = 0; y < relief.height; ++y ) {
                for ( int32_t x = 0; x < relief.width; ++x ) {
                    const int32_t column = x / cellSize;
                    const int32_t row = static_cast<int32_t>( static_cast<float>( y ) / rowSize );

                    float first = 100000.0F;
                    float second = 100000.0F;
                    int32_t id = 0;
                    for ( int32_t dy = -1; dy <= 1; ++dy ) {
                        for ( int32_t dx = -1; dx <= 1; ++dx ) {
                            const int32_t cellX = ( ( column + dx ) % columns + columns ) % columns;
                            const int32_t cellY = ( ( row + dy ) % rows + rows ) % rows;
                            const float centerX = ( static_cast<float>( column + dx ) + 0.12F + 0.76F * getNoise( cellX, cellY, seed ) ) * static_cast<float>( cellSize );
                            const float centerY = ( static_cast<float>( row + dy ) + 0.12F + 0.76F * getNoise( cellX, cellY, seed + 1 ) ) * rowSize;
                            const float distanceX = static_cast<float>( x ) + 0.5F - centerX;
                            const float distanceY = ( static_cast<float>( y ) + 0.5F - centerY ) * 1.15F;
                            const float distance = std::sqrt( distanceX * distanceX + distanceY * distanceY );
                            if ( distance < first ) {
                                second = first;
                                first = distance;
                                id = cellX * 57 + cellY;
                            }
                            else {
                                second = std::min( second, distance );
                            }
                        }
                    }

                    const float border = ( second - first ) * 0.5F - gap
                                         - ( getSmoothNoise( static_cast<float>( x ) / 4, static_cast<float>( y ) / 4, patternSize / 4, seed ) - 0.5F ) * 1.6F;
                    if ( border <= 0.0F ) {
                        continue;
                    }

                    const size_t index = relief.getIndex( x, y );
                    const float edge = std::min( border / bevel, 1.0F );
                    const float dome = std::sqrt( edge );
                    const float texture = detail.get( x + id * 37, y + id * 91 );
                    const float tone = brightness + ( getNoise( id, 7, seed ) - 0.5F ) * 0.2F;
                    relief.heights[index] = 1.0F + dome * flatness + texture * 0.6F;
                    relief.values[index] = ( tone + texture * 0.18F ) * ( 0.62F + 0.38F * dome );
                }
            }
        }

        // Moss, sand or heat between stones and in low places.
        void addSecondMaterial( Relief & relief, const int32_t seed, const float amount, const float limitHeight )
        {
            for ( int32_t y = 0; y < relief.height; ++y ) {
                for ( int32_t x = 0; x < relief.width; ++x ) {
                    const float px = static_cast<float>( x );
                    const float py = static_cast<float>( y );
                    const float noise
                        = 0.6F * getSmoothNoise( px / 24, py / 24, patternSize / 24, seed ) + 0.4F * getSmoothNoise( px / 6, py / 6, patternSize / 6, seed + 1 );
                    const size_t index = relief.getIndex( x, y );
                    const float low = std::clamp( ( limitHeight - relief.heights[index] ) * 0.5F, 0.0F, 1.0F );
                    const float value = std::clamp( ( noise - 1.0F + amount ) * 7.0F, 0.0F, 1.0F ) * ( 0.35F + 0.65F * low );
                    relief.mixes[index] = std::max( relief.mixes[index], value );
                    relief.values[index] += value * 0.12F * low;
                }
            }
        }

        void fillGround( Relief & relief, const Detail & detail, const float brightness )
        {
            for ( int32_t y = 0; y < relief.height; ++y ) {
                for ( int32_t x = 0; x < relief.width; ++x ) {
                    const size_t index = relief.getIndex( x, y );
                    const float texture = detail.get( x * 2, y * 2 );
                    relief.values[index] = brightness * ( 1.0F + texture * 0.5F );
                    relief.heights[index] = texture * 0.5F;
                }
            }
        }

        Surface makeFloorPattern( const Theme theme, const Detail & stone )
        {
            const Mood & mood = getMood( theme );
            const int32_t seed = 100 + static_cast<int32_t>( theme ) * 1000;

            Relief relief( patternSize, patternSize );
            fillGround( relief, stone, theme == Theme::WARRENS ? 0.26F : 0.13F );

            if ( theme == Theme::WARRENS ) {
                // Trodden earth with flat stones.
                addRocks( relief, stone, 24, seed, 0.46F, 2.0F, 4.0F, 1.3F );

                for ( int32_t y = 0; y < patternSize; ++y ) {
                    for ( int32_t x = 0; x < patternSize; ++x ) {
                        const float earth = getSmoothNoise( static_cast<float>( x ) / 32, static_cast<float>( y ) / 32, patternSize / 32, seed + 5 );
                        const float value = std::clamp( ( earth - 0.45F ) * 6.0F, 0.0F, 1.0F );
                        const float texture = stone.get( x + 100, y + 37 );
                        const size_t index = relief.getIndex( x, y );
                        relief.values[index] = relief.values[index] * ( 1 - value ) + ( 0.40F + texture * 0.12F ) * value;
                        relief.heights[index] = relief.heights[index] * ( 1 - value ) + ( 1.6F + texture * 0.7F ) * value;
                    }
                }
            }

            for ( int32_t tileY = 0; tileY < patternTiles; ++tileY ) {
                for ( int32_t tileX = 0; tileX < patternTiles; ++tileX ) {
                    const float left = static_cast<float>( tileX * tileSize );
                    const float top = static_cast<float>( tileY * tileSize );
                    const int32_t id = seed + tileY * patternTiles + tileX;
                    const float size = static_cast<float>( tileSize );
                    const float half = size / 2;
                    const uint32_t kind = getHash( tileX, tileY, seed ) % 16;
                    const float brightness = theme == Theme::FURNACE ? 0.44F : 0.48F;

                    if ( theme != Theme::WARRENS ) {
                        const auto add = [&relief, &stone, id, brightness, left, top]( const int32_t number, const Slab & slab ) {
                            addSlab( relief, { left + slab.left, top + slab.top, left + slab.right, top + slab.bottom }, stone, id * 16 + number, brightness, 2.2F, 3.5F,
                                     2.6F );
                        };

                        if ( kind < 6 ) {
                            add( 0, { 1, 1, size - 1, size - 1 } );
                        }
                        else if ( kind < 9 ) {
                            add( 0, { 1, 1, size - 1, half - 0.5F } );
                            add( 1, { 1, half + 0.5F, size - 1, size - 1 } );
                        }
                        else if ( kind < 11 ) {
                            add( 0, { 1, 1, half - 0.5F, size - 1 } );
                            add( 1, { half + 0.5F, 1, size - 1, size - 1 } );
                        }
                        else if ( kind < 13 ) {
                            add( 0, { 1, 1, size - 1, half - 0.5F } );
                            add( 1, { 1, half + 0.5F, half - 0.5F, size - 1 } );
                            add( 2, { half + 0.5F, half + 0.5F, size - 1, size - 1 } );
                        }
                        else {
                            add( 0, { 1, 1, half - 0.5F, half - 0.5F } );
                            add( 1, { half + 0.5F, 1, size - 1, half - 0.5F } );
                            add( 2, { 1, half + 0.5F, half - 0.5F, size - 1 } );
                            add( 3, { half + 0.5F, half + 0.5F, size - 1, size - 1 } );
                        }
                    }

                    if ( getHash( tileX, tileY, seed + 1 ) % 5 < 2 ) {
                        const float angle = getNoise( tileX, tileY, seed + 2 ) * 6.28F;
                        addCrack( relief, left + half - std::cos( angle ) * 14, top + half - std::sin( angle ) * 14, angle, 34, id, 0.9F );
                    }
                }
            }

            addSecondMaterial( relief, seed + 40, theme == Theme::FURNACE ? 0.30F : ( theme == Theme::CRYPT ? 0.42F : 0.36F ), theme == Theme::FURNACE ? 0.9F : 2.2F );

            return relief.build( mood.floor, mood.floorSecond, 2.4F );
        }

        Surface makeTopPattern( const Theme theme, const Detail & stone )
        {
            const int32_t seed = 300 + static_cast<int32_t>( theme ) * 1000;

            Relief relief( patternSize, patternSize );
            fillGround( relief, stone, 0.22F );
            addRocks( relief, stone, theme == Theme::WARRENS ? 32 : 24, seed, 0.42F, 1.5F, 5.0F, 1.6F );
            return relief.build( getMood( theme ).top, getMood( theme ).top, 1.6F );
        }

        Surface makeFacePattern( const Theme theme, const Detail & stone, const bool isCracked )
        {
            const Mood & mood = getMood( theme );
            const int32_t seed = 500 + static_cast<int32_t>( theme ) * 1000;

            // The pattern is higher than the wall to have no repeated pixels at the top and at the bottom.
            Relief relief( patternSize, wallFaceHeight + 12 );
            fillGround( relief, stone, 0.12F );

            const float height = static_cast<float>( wallFaceHeight );

            if ( theme == Theme::WARRENS ) {
                Relief rocks( patternSize, 48 );
                fillGround( rocks, stone, 0.12F );
                addRocks( rocks, stone, 16, seed, 0.52F, 1.2F, 5.0F, 3.0F );
                for ( int32_t y = 0; y < relief.height; ++y ) {
                    for ( int32_t x = 0; x < relief.width; ++x ) {
                        relief.values[relief.getIndex( x, y )] = rocks.values[rocks.getIndex( x, y )];
                        relief.heights[relief.getIndex( x, y )] = rocks.heights[rocks.getIndex( x, y )];
                    }
                }
            }
            else {
                const int32_t rows = theme == Theme::CRYPT ? 3 : 2;
                const int32_t brickWidth = theme == Theme::CRYPT ? 24 : 32;
                const float brickHeight = height / static_cast<float>( rows );
                for ( int32_t row = 0; row < rows; ++row ) {
                    float x = static_cast<float>( ( row % 2 ) * brickWidth / 2 );
                    const float end = x + static_cast<float>( patternSize );
                    int32_t number = 0;
                    while ( x < end - 1 ) {
                        float width = static_cast<float>( brickWidth ) + std::floor( ( getNoise( row, number, seed ) - 0.5F ) * 10.0F );
                        if ( x + width > end - 14 ) {
                            width = end - x;
                        }
                        const float top = std::round( brickHeight * static_cast<float>( row ) );
                        const float bottom = std::round( brickHeight * static_cast<float>( row + 1 ) );
                        addSlab( relief, { x + 0.5F, top + 0.5F, x + width - 0.5F, bottom - 0.5F }, stone, seed + row * 100 + number, 0.54F, 1.8F, 2.5F, 2.4F );
                        x += width;
                        ++number;
                    }
                }
            }

            for ( int32_t i = 0; i < patternTiles; ++i ) {
                if ( isCracked ) {
                    const float x = static_cast<float>( i * tileSize ) + static_cast<float>( tileSize ) / 2;
                    for ( int32_t k = 0; k < 6; ++k ) {
                        addCrack( relief, x, height * 0.45F, static_cast<float>( k ) * 1.05F + getNoise( i, k, seed ), 24, seed + i * 10 + k, 1.3F );
                    }
                    // Fallen out stones.
                    for ( int32_t y = 0; y < wallFaceHeight; ++y ) {
                        for ( int32_t dx = -14; dx <= 14; ++dx ) {
                            const float distance = std::hypot( static_cast<float>( dx ) / 9.0F, ( static_cast<float>( y ) - height * 0.45F ) / 7.0F )
                                                   + ( getSmoothNoise( static_cast<float>( dx + 20 ) / 4, static_cast<float>( y ) / 4, 64, seed + i ) - 0.5F ) * 1.1F;
                            if ( distance < 1.0F ) {
                                const size_t index = relief.getIndex( static_cast<int32_t>( x ) + dx, y );
                                relief.values[index] *= 0.12F + 0.2F * distance;
                                relief.heights[index] = -2.0F;
                            }
                        }
                    }
                }
                else if ( getHash( i, 3, seed ) % 3 == 0 ) {
                    addCrack( relief, static_cast<float>( i * tileSize ) + getNoise( i, 4, seed ) * 40, 4, 1.2F, 22, seed + i, 0.8F );
                }
            }

            // Moss and wet spots grow from the bottom, heat goes up from below.
            for ( int32_t y = 0; y < relief.height; ++y ) {
                for ( int32_t x = 0; x < relief.width; ++x ) {
                    const float px = static_cast<float>( x );
                    const float vertical = static_cast<float>( y ) / height;
                    const float noise = 0.65F * getSmoothNoise( px / 24, 0.5F, patternSize / 24, seed + 9 )
                                        + 0.35F * getSmoothNoise( px / 4, static_cast<float>( y ) / 4, patternSize / 4, seed + 8 );
                    const size_t index = relief.getIndex( x, y );
                    const float power = theme == Theme::FURNACE ? ( relief.heights[index] < 0.7F ? 1.0F : 0.0F ) : 1.0F;
                    relief.mixes[index] = std::clamp( ( noise + vertical * 0.45F - 0.86F ) * 6.0F, 0.0F, 1.0F ) * 0.9F * power;
                }
            }

            Surface surface = relief.build( mood.wall, mood.wallSecond, 2.6F );

            // The top of the wall hangs over the face and the bottom is darker as well.
            for ( int32_t y = 0; y < surface.height; ++y ) {
                const float fromTop = std::min( 0.45F + static_cast<float>( y ) * 0.14F, 1.0F );
                const float fromBottom = std::min( 0.62F + static_cast<float>( wallFaceHeight - 1 - y ) * 0.05F, 1.0F );
                const uint32_t value = static_cast<uint32_t>( std::clamp( fromTop * fromBottom, 0.0F, 1.0F ) * 256.0F );
                for ( int32_t x = 0; x < surface.width; ++x ) {
                    surface.at( x, y ) = darken( surface.get( x, y ), value );
                }
            }

            return surface;
        }

        Stones makeStones( const Theme theme )
        {
            const Detail stone( Assets::getImage( ICN::STONEBAK, 0 ), 0 );

            Stones stones;
            stones.floor = makeFloorPattern( theme, stone );
            stones.top = makeTopPattern( theme, stone );
            stones.face = makeFacePattern( theme, stone, false );
            stones.crackedFace = makeFacePattern( theme, stone, true );
            return stones;
        }

        bool isWallType( const TileType type )
        {
            return type == TileType::WALL || type == TileType::CRACKED_WALL || type == TileType::NOTHING;
        }
    }

    // ---------------------------------------------------------------- State of the view

    namespace
    {
        // A tile map of brightness from one static light, it is needed to stop the light at walls.
        struct LightMask
        {
            int32_t left{ 0 };
            int32_t top{ 0 };
            int32_t size{ 0 };
            std::vector<float> values;
        };

        struct LightSource
        {
            float x{ 0 };
            float y{ 0 };
            // In pixels.
            float radius{ 100 };
            Rgb color;
            const LightMask * mask{ nullptr };
            // Lights which are not affected by the sight of the hero.
            bool isAlwaysVisible{ false };
        };

        struct SpriteStyle
        {
            bool isFlipped{ false };
            float scaleX{ 1 };
            float scaleY{ 1 };
            // 0 .. 256
            uint32_t alpha{ 256 };
            // The color which replaces the original one before and after the light. 0 .. 256.
            Color tint{ 0 };
            uint32_t tintPower{ 0 };
            Color flash{ 0 };
            uint32_t flashPower{ 0 };
            Color outline{ 0 };
            uint32_t outlinePower{ 0 };
            // The light is taken from this row of the floor. A negative value means that no light is needed.
            float lightY{ -1 };
            // To see creatures well even in a dark place.
            float minLight{ 0 };
        };

        enum class Icon : uint8_t
        {
            HEART,
            KEY,
            OIL,
            EXCLAMATION,
            STAR,
            SLEEP,
            STUN,
            FROZEN,
            BURNING,
            POISON,
            FEAR,
            CHARM,
            MARK,
            BOMB
        };

        struct IconImage
        {
            std::vector<const char *> rows;
        };

        const IconImage & getIcon( const Icon icon )
        {
            // . transparent, # outline, letters - colors, see getIconColor().
            static const std::vector<IconImage> icons{
                { { "..###...###..", ".#RRR#.#RRR#.", "#RPPRR#RRRRR#", "#RPWRRRRRRRD#", "#RPRRRRRRRRD#", "#RRRRRRRRRDD#", ".#RRRRRRRRD#.", "..#RRRRRRD#..",
                    "...#RRRRD#...", "....#RRD#....", ".....#D#.....", "......#......" } },
                { { "..####........", ".#YYYY#.......", "#YY##YO#######", "#Y#..#YYYYYYY#", "#Y#..#YOOYOYO#", "#YY##YO##O#O#.", ".#YYOO#..#.#..", "..####........" } },
                { { "...####...", "...#NN#...", "...#nn#...", "..##WW##..", ".#WOOOOW#.", "#WOOYYOOB#", "#OOYWYYOO#", "#OOYYYYOo#", "#OOOYYOOo#", "#oOOOOOoo#",
                    ".#oooooo#.", "..######.." } },
                { { ".####.", "#PRRR#", "#PRRD#", "#PRRD#", "#PRRD#", ".#RD#.", ".#RD#.", "..##..", ".#RD#.", "#PRRD#", "#RRDD#", ".####." } },
                { { "....#....", "...#V#...", "...#V#...", "####V####", "#VVVWVVV#", ".#VWWWV#.", "..#VWV#..", ".#VVVVV#.", ".#V###V#.", ".##...##." } },
                { { ".######.", "#CCCCCC#", ".####CC#", "..#CC#..", ".#CC####", "#CCCCCC#", ".######." } },
                { { "..#####..", ".#YYYYY#.", "#Y#####Y#", "#Y#YYY#Y#", "#Y#Y#Y#Y#", "#Y#YY##Y#", "#YY###YY#", ".#YYYYY#.", "..#####.." } },
                { { "....#....", ".##.#.##.", ".#C#C#C#.", "..#CWC#..", "##CWWWC##", "..#CWC#..", ".#C#C#C#.", ".##.#.##.", "....#...." } },
                { { "....#....", "...#O#...", "..#OO#...", "..#OYO#..", ".#OYYO##.", "#OYYWYOO#", "#OYWWYYO#", "#ROYWYOR#", ".#RROOR#.", "..#####.." } },
                { { "....#....", "...#G#...", "...#G#...", "..#GGG#..", ".#GWGGG#.", "#GWGGGGg#", "#GGGGGGg#", "#GGGGGgg#", ".#gGGgg#.", "..#####.." } },
                { { ".#######.", "#VVVVVVV#", "#V#VVV#V#", "#V#VVV#V#", "#VVVVVVV#", "#VV###VV#", "#V#VVV#V#", ".#VVVVV#.", "..#####.." } },
                { { ".##...##.", "#PP#.#PP#", "#PWP#PPP#", "#PPPPPPP#", "#PPPPPPP#", ".#PPPPP#.", "..#PPP#..", "...#P#...", "....#...." } },
                { { "...###...", ".##RRR##.", "#R##R##R#", "#R#.#.#R#", "#RR###RR#", "#R#.#.#R#", "#R##R##R#", ".##RRR##.", "...###..." } },
                { { "........##..", ".......#YO#.", "......#N##..", "...####N#...", "..#BBBB##...", ".#BWWBBBB#..", ".#BWBBBBB#..", ".#BBBBBBB#..", ".#BBBBBBd#..",
                    ".#BBBBBdd#..", "..#BBddd#...", "...#####...." } },
            };

            return icons[static_cast<size_t>( icon )];
        }

        Color getIconColor( const char value )
        {
            switch ( value ) {
            case 'R':
                return makeColor( 226, 40, 40 );
            case 'D':
                return makeColor( 140, 14, 20 );
            case 'P':
                return makeColor( 255, 140, 140 );
            case 'W':
                return makeColor( 255, 255, 255 );
            case 'Y':
                return makeColor( 255, 226, 80 );
            case 'O':
                return makeColor( 240, 150, 40 );
            case 'o':
                return makeColor( 190, 96, 20 );
            case 'N':
                return makeColor( 170, 120, 70 );
            case 'n':
                return makeColor( 120, 76, 40 );
            case 'B':
                return makeColor( 84, 88, 100 );
            case 'd':
                return makeColor( 48, 50, 60 );
            case 'V':
                return makeColor( 190, 140, 235 );
            case 'C':
                return makeColor( 160, 226, 236 );
            case 'G':
                return makeColor( 120, 200, 70 );
            case 'g':
                return makeColor( 60, 130, 40 );
            default:
                return makeColor( 12, 8, 10 );
            }
        }

        Color getRarityColor( const Rarity rarity )
        {
            switch ( rarity ) {
            case Rarity::LEGENDARY:
                return makeColor( 255, 196, 60 );
            case Rarity::RARE:
                return makeColor( 180, 100, 255 );
            default:
                return makeColor( 130, 190, 230 );
            }
        }

        Color getConsumableColor( const int32_t kind )
        {
            switch ( static_cast<Consumable>( kind ) ) {
            case Consumable::SULFUR:
                return makeColor( 255, 200, 70 );
            case Consumable::CRYSTAL:
                return makeColor( 255, 90, 100 );
            default:
                return makeColor( 200, 220, 240 );
            }
        }

        // Ordered dithering: neighbouring pixels are rounded in different directions, so gradients of light are smooth. The values are 0 .. 8, 4 on the average.
        constexpr std::array<std::array<uint32_t, 4>, 4> ditherPattern{ { { 0, 4, 1, 5 }, { 6, 2, 7, 3 }, { 2, 6, 1, 5 }, { 8, 4, 7, 3 } } };

        bool isBlockingLight( const TileType type )
        {
            return type == TileType::WALL || type == TileType::CRACKED_WALL || type == TileType::NOTHING || type == TileType::LOCKED_DOOR;
        }
    }

    struct View::Data
    {
        explicit Data( World & world_ )
            : world( world_ )
            , palette( getPalette() )
            , torchFlames{ Flame( 1.0F ), Flame( 1.0F ), Flame( 1.0F ) }
            , fireColors( makeFlameColors( { { { 60, 0, 0 }, { 170, 30, 6 }, { 240, 112, 20 }, { 255, 206, 80 }, { 255, 250, 210 } } } ) )
        {
            // Do nothing.
        }

        World & world;
        const PaletteTables & palette;

        // ------------------------------------------------------------ Floor

        int32_t width{ 0 };
        int32_t height{ 0 };
        Theme theme{ Theme::CRYPT };
        // The copy which is changed at the moment when the player sees it.
        std::vector<Cell> cells;
        std::vector<Pickup> pickups;
        std::vector<Bomb> bombs;

        // They change smoothly: 0 .. 1.
        std::vector<float> visibility;
        std::vector<float> exploration;
        std::vector<float> spikes;
        std::vector<float> bars;

        Stones stones;
        int32_t stonesTheme{ -1 };
        // The whole floor without anything that moves.
        Surface ground;
        std::vector<uint8_t> isGroundReady;

        std::map<int32_t, LightMask> masks;

        // ------------------------------------------------------------ Creatures and effects

        std::vector<Visual> visuals;
        std::vector<Remains> remains;
        std::vector<Particle> particles;
        std::vector<Flight> flights;
        std::vector<Bolt> bolts;
        std::vector<Animation> animations;
        std::vector<Flash> flashes;
        std::vector<Wave> waves;
        std::vector<Label> labels;

        std::array<Flame, 3> torchFlames;
        std::array<uint32_t, 64> fireColors;
        double flameTime{ 0 };

        // ------------------------------------------------------------ Events

        std::vector<Event> queue;
        size_t queuePosition{ 0 };
        double stepTime{ 0 };
        double timeScale{ 1 };

        // See View::setNextStepTime().
        double nextStepTime{ -1 };
        // Events of the current step which happen after the weapon or the projectile reaches its target.
        std::vector<Event> delayedEvents;
        double delayedTime{ 0 };
        double busyTime{ 0 };
        bool isSynchronized{ true };
        Pos blowFrom;
        bool isSkipping{ false };

        // ------------------------------------------------------------ Camera and light

        double time{ 0 };
        // The center of the picture on the floor and its speed.
        double cameraX{ 0 };
        double cameraY{ 0 };
        double cameraSpeedX{ 0 };
        double cameraSpeedY{ 0 };
        // The camera looks a bit forward.
        double lookX{ 0 };
        double lookY{ 0 };
        bool isCameraReady{ false };

        // The output of the current frame: pixels of the screen.
        uint8_t * output{ nullptr };
        int32_t outputWidth{ 0 };
        int32_t outputHeight{ 0 };
        int32_t scale{ 1 };
        // The left top corner of the screen on the floor.
        double viewX{ 0 };
        double viewY{ 0 };
        // The position of the pixel (0, 0) of the floor on the screen.
        int32_t originX{ 0 };
        int32_t originY{ 0 };
        // The left top corner of the background on the floor.
        int32_t left{ 0 };
        int32_t top{ 0 };
        double shakePower{ 0 };
        double slowTime{ 0 };
        // Light of the hero's torch: 0 - no fire, 1 - full.
        double torchRadius{ 0 };
        double torchPower{ 1 };
        double flicker{ 1 };
        float hurtPower{ 0 };
        // The little flame which flies near the hero.
        float flameX{ 0 };
        float flameY{ 0 };

        // Everything that belongs to the floor, in pixels of the art and in true colors.
        Surface scene;
        // The same in colors of the palette.
        std::vector<uint8_t> background;

        int32_t nodeColumns{ 0 };
        int32_t nodeRows{ 0 };
        std::vector<float> lightRed;
        std::vector<float> lightGreen;
        std::vector<float> lightBlue;
        std::vector<float> lightX;
        std::vector<float> lightY;
        std::vector<float> nodeVisibility;
        std::vector<float> nodeExploration;
        std::vector<LightSource> lights;

        // ------------------------------------------------------------ Helpers

        size_t getIndex( const Pos & pos ) const
        {
            return static_cast<size_t>( pos.y ) * static_cast<size_t>( width ) + static_cast<size_t>( pos.x );
        }

        bool isInside( const Pos & pos ) const
        {
            return pos.x >= 0 && pos.y >= 0 && pos.x < width && pos.y < height;
        }

        TileType getType( const Pos & pos ) const
        {
            return isInside( pos ) ? cells[getIndex( pos )].type : TileType::NOTHING;
        }

        bool isVisible( const Pos & pos ) const
        {
            return isInside( pos ) && cells[getIndex( pos )].isVisible;
        }

        static float getCenterX( const Pos & pos )
        {
            return static_cast<float>( pos.x * tileSize + tileSize / 2 );
        }

        static float getCenterY( const Pos & pos )
        {
            return static_cast<float>( pos.y * tileSize + tileSize / 2 );
        }

        Visual * getVisual( const int32_t id )
        {
            for ( Visual & visual : visuals ) {
                if ( visual.actor.id == id ) {
                    return &visual;
                }
            }
            return nullptr;
        }

        // ------------------------------------------------------------ Parts, see below.

        void reset();
        void updateCells( const bool isEverything );
        void synchronize();
        Visual & addVisual( const Actor & actor );

        void bakeTile( const Pos & pos );
        Color getTopPixel( const Pos & pos, const int32_t x, const int32_t y ) const;

        void playEvent( const Event & event );
        void playStep();
        void playEverything();
        void updateQueue( const double deltaTime );
        void moveVisual( Visual & visual, const double deltaTime );
        void land( const Visual & visual );
        void updateVisuals( const double deltaTime );
        void updateEffects( const double deltaTime );
        void updateCamera( const double deltaTime );

        void startMove( Visual & visual, const Pos & from, const Pos & to, const int32_t kind );
        void addParticles( const float x, const float y, const float z, const int32_t count, const float speed, const Color start, const Color end, const float life,
                           const ParticleKind kind, const float gravity, const int32_t size );
        void addLabel( const float x, const float y, const std::string & text, const Color color, const bool isBig );
        void addDamageLabel( const float x, const float y, const int32_t amount, const Color color, const bool isBig );

        const LightMask & getMask( const Pos & pos, const int32_t radius );
        void collectLights();
        void updateLight();
        void applyLight();
        Rgb getLight( const float x, const float y ) const;

        void drawTiles();
        void drawWater( const int32_t tileX, const int32_t tileY );
        void drawChasm( const int32_t tileX, const int32_t tileY );
        void drawSpikes( const int32_t tileX, const int32_t tileY );
        void drawBars( const Pos & pos );
        void drawShadows();
        void drawMarks();
        void drawFloorObjects();
        void drawBox( const int32_t x, const int32_t y, const int32_t boxWidth, const int32_t boxHeight, const Color color, const uint32_t alpha );
        void drawGlow( const float x, const float y, const float radius, const Color color, const uint32_t power );
        void drawFlame( const Flame & flame, const std::array<uint32_t, 64> & colors, const float x, const float y, const float size, const uint32_t power );
        void drawGlowingEffects();
        void convertBackground();

        // Everything below is drawn directly on the screen.

        int32_t toScreenX( const double x ) const
        {
            return static_cast<int32_t>( std::floor( ( x - viewX ) * scale + 0.5 ) );
        }

        int32_t toScreenY( const double y ) const
        {
            return static_cast<int32_t>( std::floor( ( y - viewY ) * scale + 0.5 ) );
        }

        uint8_t getColorId( const Color color, const int32_t x, const int32_t y ) const;
        void copyBackground( const int32_t fromX, const int32_t fromY, const int32_t toX, const int32_t toY );
        void fillScreen( const int32_t fromX, const int32_t fromY, const int32_t toX, const int32_t toY, const uint8_t colorId );
        void blendScreen( const int32_t fromX, const int32_t fromY, const int32_t toX, const int32_t toY, const Color color, const uint32_t alpha );
        void drawBlock( const double x, const double y, const int32_t blockWidth, const int32_t blockHeight, const Color color, const uint32_t alpha = 256 );
        void drawSprite( const fheroes2::Sprite & sprite, const double x, const double y, const SpriteStyle & style );
        void drawIcon( const Icon icon, const double x, const double y, const uint32_t alpha );
        void drawScreenFlame( const Flame & flame, const double x, const double y, const float size );
        void drawScreenLine( const double fromX, const double fromY, const double toX, const double toY, const Color color, const uint32_t alpha );
        void drawBall( const double x, const double y, const int32_t radius, const Color outside, const Color inside );
        void drawRemains();
        void drawCreature( const Visual & visual );
        void drawPickup( const Pickup & pickup );
        void drawObjects();
        void drawSigns();
        void drawEffects();
        void drawLabels();
        void drawPrices();
    };

    // ---------------------------------------------------------------- Floor

    void View::Data::reset()
    {
        width = world.floor.width;
        height = world.floor.height;
        theme = world.floor.theme;
        cells = world.floor.cells;
        pickups = world.floor.pickups;
        bombs = world.bombs;

        visibility.assign( cells.size(), 0.0F );
        exploration.assign( cells.size(), 0.0F );
        spikes.assign( cells.size(), 0.0F );
        bars.assign( cells.size(), 0.0F );
        for ( size_t i = 0; i < cells.size(); ++i ) {
            bars[i] = cells[i].type == TileType::CLOSED_BARS ? 1.0F : 0.0F;
        }

        if ( stonesTheme != static_cast<int32_t>( theme ) ) {
            stones = makeStones( theme );
            stonesTheme = static_cast<int32_t>( theme );
        }

        ground.resize( width * tileSize, height * tileSize );
        isGroundReady.assign( cells.size(), 0 );
        masks.clear();

        visuals.clear();
        remains.clear();
        particles.clear();
        flights.clear();
        bolts.clear();
        animations.clear();
        flashes.clear();
        waves.clear();
        labels.clear();

        queue.clear();
        queuePosition = 0;
        delayedEvents.clear();
        stepTime = 0;
        delayedTime = 0;
        busyTime = 0;

        isCameraReady = false;
        // The flame flares up at the beginning of every floor.
        torchRadius = 0;

        synchronize();
    }

    void View::Data::updateCells( const bool isEverything )
    {
        if ( world.floor.cells.size() != cells.size() ) {
            return;
        }

        bool isChanged = false;

        for ( size_t i = 0; i < cells.size(); ++i ) {
            const Cell & from = world.floor.cells[i];
            Cell & to = cells[i];

            to.isVisible = from.isVisible;
            to.isExplored = from.isExplored;

            if ( !isEverything ) {
                continue;
            }

            if ( to.type != from.type ) {
                isChanged = true;

                const int32_t x = static_cast<int32_t>( i ) % width;
                const int32_t y = static_cast<int32_t>( i ) / width;
                for ( int32_t dy = -1; dy <= 1; ++dy ) {
                    for ( int32_t dx = -1; dx <= 1; ++dx ) {
                        if ( isInside( { x + dx, y + dy } ) ) {
                            isGroundReady[getIndex( { x + dx, y + dy } )] = 0;
                        }
                    }
                }
            }

            to = from;
        }

        if ( isChanged ) {
            masks.clear();
        }
    }

    void View::Data::synchronize()
    {
        updateCells( true );
        pickups = world.floor.pickups;
        bombs = world.bombs;

        std::vector<const Actor *> actors;
        actors.push_back( &world.hero );
        for ( const Actor & enemy : world.enemies ) {
            if ( enemy.isAlive() ) {
                actors.push_back( &enemy );
            }
        }

        for ( const Actor * actor : actors ) {
            Visual * visual = getVisual( actor->id );
            if ( visual == nullptr ) {
                visual = &addVisual( *actor );
            }

            visual->actor = *actor;
            visual->hp = actor->hp;
            visual->maxHp = actor->maxHp;

            const float x = getCenterX( actor->pos );
            const float y = getCenterY( actor->pos );
            const float distance = std::fabs( visual->toX - x ) + std::fabs( visual->toY - y );
            if ( distance > static_cast<float>( tileSize ) * 3.5F ) {
                // It should not happen but the picture must always be right.
                visual->x = x;
                visual->y = y;
                visual->path.clear();
            }
            else if ( distance > 0.5F ) {
                visual->path.push_back( { x, y, 0, 0, 0 } );
            }
            visual->toX = x;
            visual->toY = y;
        }

        visuals.erase( std::remove_if( visuals.begin(), visuals.end(),
                                       [&actors]( const Visual & visual ) {
                                           return visual.deathTime < 0 && std::none_of( actors.begin(), actors.end(), [&visual]( const Actor * actor ) {
                                                      return actor->id == visual.actor.id;
                                                  } );
                                       } ),
                       visuals.end() );

        isSynchronized = true;
    }

    Visual & View::Data::addVisual( const Actor & actor )
    {
        Visual visual;
        visual.actor = actor;
        visual.x = getCenterX( actor.pos );
        visual.y = getCenterY( actor.pos );
        visual.toX = visual.x;
        visual.toY = visual.y;
        visual.hp = actor.hp;
        visual.maxHp = actor.maxHp;
        visual.shownHp = static_cast<float>( actor.hp );
        visual.age = effectRandom.get( 0, 3000 );
        visual.gestureDelay = effectRandom.get( 800, 5000 );
        visual.isLookingLeft = actor.id == heroId ? actor.facing.x < 0 : world.hero.pos.x < actor.pos.x;
        visuals.push_back( std::move( visual ) );
        return visuals.back();
    }

    Color View::Data::getTopPixel( const Pos & pos, const int32_t x, const int32_t y ) const
    {
        // Coordinates are relative to the tile, 'y' starts from -wallLift.
        const int32_t globalX = pos.x * tileSize + x;
        const int32_t globalY = pos.y * tileSize + y + patternSize;
        Color color = stones.top.get( globalX % patternSize, globalY % patternSize );

        const auto isOpen = [this, &pos]( const int32_t dx, const int32_t dy ) { return !isWallType( getType( { pos.x + dx, pos.y + dy } ) ); };

        const bool isFaceVisible = isOpen( 0, 1 );
        const int32_t bottom = isFaceVisible ? wallFaceTop : tileSize - wallLift;

        // The distance to the border of the top: border stones are brighter.
        int32_t distance = 100;
        if ( isOpen( 0, -1 ) ) {
            distance = std::min( distance, y + wallLift );
        }
        if ( isFaceVisible ) {
            distance = std::min( distance, bottom - 1 - y );
        }
        if ( isOpen( -1, 0 ) ) {
            distance = std::min( distance, x );
        }
        if ( isOpen( 1, 0 ) ) {
            distance = std::min( distance, tileSize - 1 - x );
        }

        if ( distance > 8 ) {
            // Corners.
            for ( int32_t dy = -1; dy <= 1; dy += 2 ) {
                for ( int32_t dx = -1; dx <= 1; dx += 2 ) {
                    if ( isOpen( dx, dy ) && !isOpen( dx, 0 ) && !isOpen( 0, dy ) ) {
                        const int32_t cornerX = dx < 0 ? x : tileSize - 1 - x;
                        const int32_t cornerY = dy < 0 ? y + wallLift : tileSize - wallLift - 1 - y;
                        if ( cornerX < 9 && cornerY < 9 ) {
                            distance = std::min( distance, std::max( cornerX, cornerY ) );
                        }
                    }
                }
            }
        }

        const Mood & mood = getMood( theme );
        if ( distance == 0 ) {
            return toColor( mood.top.dark );
        }
        if ( distance <= 7 ) {
            const int32_t joint = ( isOpen( 0, -1 ) && y + wallLift == distance ) || ( isFaceVisible && bottom - 1 - y == distance ) ? globalX : globalY;
            const bool isJoint = distance == 7 || ( joint + ( getHash( pos.x, pos.y, 3 ) % 5 ) ) % 24 == 0;
            const Color stone = stones.face.get( ( globalX * 3 / 2 ) % patternSize, 4 + ( globalY % ( wallFaceHeight - 8 ) ) );
            color = isJoint ? toColor( mood.top.dark ) : blend( stone, toColor( mood.wall.bright ), distance <= 2 ? 90 : 20 );
            color = darken( color, 200 );
        }

        return color;
    }

    void View::Data::bakeTile( const Pos & pos )
    {
        const size_t cellIndex = getIndex( pos );
        isGroundReady[cellIndex] = 1;

        const TileType type = getType( pos );
        const int32_t startX = pos.x * tileSize;
        const int32_t startY = pos.y * tileSize;

        const auto isWallAt = [this, &pos]( const int32_t dx, const int32_t dy ) { return isWallType( getType( { pos.x + dx, pos.y + dy } ) ); };

        const Mood & mood = getMood( theme );

        if ( isWallType( type ) ) {
            const bool isFaceVisible = type != TileType::NOTHING && !isWallAt( 0, 1 );
            for ( int32_t y = 0; y < tileSize; ++y ) {
                Color * out = ground.getRow( startY + y ) + startX;
                for ( int32_t x = 0; x < tileSize; ++x, ++out ) {
                    if ( isFaceVisible && y >= wallFaceTop ) {
                        const Surface & face = type == TileType::CRACKED_WALL ? stones.crackedFace : stones.face;
                        *out = face.get( ( startX + x ) % patternSize, y - wallFaceTop );
                        // Corners of the room are darker.
                        const int32_t distance = std::min( isWallAt( -1, 1 ) ? x : 100, isWallAt( 1, 1 ) ? tileSize - 1 - x : 100 );
                        if ( distance < 10 ) {
                            *out = darken( *out, static_cast<uint32_t>( 140 + distance * 11 ) );
                        }
                    }
                    else if ( !isFaceVisible && y >= tileSize - wallLift ) {
                        *out = getTopPixel( { pos.x, pos.y + 1 }, x, y - tileSize );
                    }
                    else {
                        *out = getTopPixel( pos, x, y );
                    }
                }
            }

            if ( type == TileType::CRACKED_WALL && !isFaceVisible ) {
                // Only the top is visible: cracks are there.
                for ( int32_t i = 0; i < 4; ++i ) {
                    float x = static_cast<float>( tileSize / 2 );
                    float y = static_cast<float>( tileSize / 2 - wallLift );
                    float angle = static_cast<float>( i ) * 1.6F + 0.4F;
                    for ( int32_t k = 0; k < 22; ++k ) {
                        angle += ( getNoise( k, i, pos.x * 31 + pos.y ) - 0.5F ) * 1.4F;
                        x += std::cos( angle );
                        y += std::sin( angle );
                        const int32_t px = static_cast<int32_t>( x );
                        const int32_t py = static_cast<int32_t>( y );
                        if ( px >= 0 && py >= 0 && px < tileSize && py < tileSize ) {
                            Color & color = ground.at( startX + px, startY + py );
                            color = darken( color, 50 );
                        }
                    }
                }
            }
            return;
        }

        const bool isHorizontalPassage = isWallAt( 0, -1 ) && isWallAt( 0, 1 );

        for ( int32_t y = 0; y < tileSize; ++y ) {
            Color * out = ground.getRow( startY + y ) + startX;
            for ( int32_t x = 0; x < tileSize; ++x, ++out ) {
                if ( y >= tileSize - wallLift && isWallAt( 0, 1 ) && getType( { pos.x, pos.y + 1 } ) != TileType::NOTHING ) {
                    *out = getTopPixel( { pos.x, pos.y + 1 }, x, y - tileSize );
                    continue;
                }

                const int32_t globalX = startX + x;
                const int32_t globalY = startY + y;
                Color color = stones.floor.get( globalX % patternSize, globalY % patternSize );

                // Big soft spots, so the floor does not look the same everywhere.
                const float spot = getSmoothNoise( static_cast<float>( globalX ) / 110, static_cast<float>( globalY ) / 110, 1024, 77 );
                color = darken( color, static_cast<uint32_t>( 190 + spot * 90 ) );

                // The shadow of walls.
                float shadow = 1;
                if ( isWallAt( 0, -1 ) ) {
                    shadow = std::min( shadow, 0.45F + static_cast<float>( y ) * 0.045F );
                }
                if ( isWallAt( -1, 0 ) ) {
                    shadow = std::min( shadow, 0.62F + static_cast<float>( x ) * 0.045F );
                }
                if ( isWallAt( 1, 0 ) ) {
                    shadow = std::min( shadow, 0.62F + static_cast<float>( tileSize - 1 - x ) * 0.045F );
                }
                color = darken( color, static_cast<uint32_t>( shadow * 256 ) );

                if ( type == TileType::DOORWAY || type == TileType::CLOSED_BARS || type == TileType::LOCKED_DOOR ) {
                    // Side posts and the threshold.
                    const int32_t along = isHorizontalPassage ? x : y;
                    if ( along > 14 && along < 33 ) {
                        const bool isEdge = along == 15 || along == 32;
                        const Color stone = stones.face.get( ( globalX + globalY ) % patternSize, 4 + ( ( isHorizontalPassage ? y : x ) % ( wallFaceHeight - 8 ) ) );
                        color = isEdge ? toColor( mood.floor.dark ) : darken( stone, static_cast<uint32_t>( shadow * 220 ) );
                    }
                }

                *out = color;
            }
        }

        if ( type == TileType::STAIRS ) {
            // Steps go down into the darkness.
            constexpr int32_t stepCount{ 6 };
            for ( int32_t y = 4; y < 44; ++y ) {
                for ( int32_t x = 4; x < 44; ++x ) {
                    const int32_t step = ( x - 4 ) * stepCount / 40;
                    const int32_t inside = ( x - 4 ) % 7;
                    const bool isBorder = x < 6 || x > 41 || y < 7 || y > 41;
                    Color color = stones.face.get( ( startX + x * 2 ) % patternSize, 6 + ( y % 24 ) );
                    if ( isBorder ) {
                        color = blend( color, toColor( mood.wall.bright ), 100 );
                        if ( x == 4 || y == 4 || x == 43 || y == 43 || x == 6 || y == 7 ) {
                            color = darken( color, 90 );
                        }
                    }
                    else {
                        color = darken( color, static_cast<uint32_t>( std::max( 250 - step * 38, 20 ) ) );
                        if ( inside == 0 ) {
                            color = blend( color, toColor( mood.wall.bright ), static_cast<uint32_t>( std::max( 150 - step * 26, 0 ) ) );
                        }
                        else if ( inside > 4 ) {
                            color = darken( color, 120 );
                        }
                        // The shadow of the upper border.
                        if ( y < 8 + step * 3 ) {
                            color = darken( color, 90 );
                        }
                    }
                    ground.at( startX + x, startY + y ) = color;
                }
            }
        }
        else if ( type == TileType::SPIKES ) {
            for ( int32_t i = 0; i < 9; ++i ) {
                const int32_t holeX = 10 + ( i % 3 ) * 14;
                const int32_t holeY = 11 + ( i / 3 ) * 14;
                for ( int32_t y = -2; y <= 2; ++y ) {
                    for ( int32_t x = -4; x <= 4; ++x ) {
                        if ( x * x + y * y * 4 <= 17 ) {
                            Color & color = ground.at( startX + holeX + x, startY + holeY + y );
                            color = y == 2 || ( y == 1 && std::abs( x ) > 2 ) ? blend( color, makeColor( 200, 190, 180 ), 90 ) : makeColor( 8, 6, 8 );
                        }
                    }
                }
            }
        }
        else if ( type == TileType::LOCKED_DOOR ) {
            // Wood with iron. Doors in horizontal walls are visible from the front.
            const int32_t doorLeft = isHorizontalPassage ? 16 : 0;
            const int32_t doorRight = isHorizontalPassage ? 32 : tileSize;
            const int32_t doorTop = isHorizontalPassage ? 0 : 2;
            for ( int32_t y = doorTop; y < tileSize - ( isHorizontalPassage ? wallLift : 0 ); ++y ) {
                for ( int32_t x = doorLeft; x < doorRight; ++x ) {
                    const int32_t across = isHorizontalPassage ? y : x;
                    const int32_t down = isHorizontalPassage ? x - doorLeft : y;
                    const float grain = getSmoothNoise( static_cast<float>( across ) / 2, static_cast<float>( down ) / 14, 512, pos.x + pos.y * 3 );
                    Rgb rgb = mix( { 58, 32, 16 }, { 142, 88, 44 }, grain );
                    if ( across % 8 == 0 ) {
                        rgb = { 26, 14, 8 };
                    }
                    const bool isTop = !isHorizontalPassage && y < 8;
                    if ( isTop ) {
                        rgb = mix( rgb, { 176, 120, 66 }, 0.5F );
                    }
                    const int32_t band = isHorizontalPassage ? -1 : y;
                    if ( ( band >= 14 && band < 19 ) || ( band >= 36 && band < 41 ) ) {
                        rgb = across % 8 == 4 && ( band == 16 || band == 38 ) ? Rgb{ 210, 210, 214 }
                                                                              : ( band == 14 || band == 36 ? Rgb{ 150, 150, 158 } : Rgb{ 84, 84, 94 } );
                    }
                    if ( x == doorLeft || x == doorRight - 1 || y == doorTop ) {
                        rgb = { 20, 12, 8 };
                    }
                    ground.at( startX + x, startY + y ) = toColor( rgb );
                }
            }

            // The golden lock.
            for ( int32_t y = 0; y < 12; ++y ) {
                for ( int32_t x = 0; x < 12; ++x ) {
                    const int32_t dx = x * 2 - 11;
                    const int32_t dy = y * 2 - 11;
                    if ( dx * dx + dy * dy < 130 ) {
                        const bool isHole = ( std::abs( dx ) < 3 && dy > -5 && dy < 7 ) || ( dx * dx + ( dy + 3 ) * ( dy + 3 ) < 14 );
                        const bool isEdge = dx * dx + dy * dy > 84;
                        ground.at( startX + 18 + x, startY + ( isHorizontalPassage ? 12 : 21 ) + y )
                            = isHole ? makeColor( 20, 12, 4 )
                                     : ( isEdge ? makeColor( 150, 96, 20 ) : ( dx + dy < 0 ? makeColor( 255, 226, 110 ) : makeColor( 220, 166, 50 ) ) );
                    }
                }
            }
        }
        else if ( type == TileType::FLOOR ) {
            // Small things on the floor.
            const uint32_t kind = getHash( pos.x, pos.y, 900 + world.depth ) % 100;
            const float chance = getNoise( pos.x, pos.y, 901 + world.depth );
            if ( kind < 14 ) {
                // Rubble.
                for ( int32_t i = 0; i < 7; ++i ) {
                    const int32_t x = 6 + static_cast<int32_t>( getHash( pos.x + i, pos.y, 902 ) % 34 );
                    const int32_t y = 8 + static_cast<int32_t>( getHash( pos.x, pos.y + i, 903 ) % 24 );
                    const int32_t size = 1 + static_cast<int32_t>( getHash( i, pos.y, 904 ) % 3 );
                    for ( int32_t dy = 0; dy <= size; ++dy ) {
                        for ( int32_t dx = 0; dx <= size + 1; ++dx ) {
                            Color & color = ground.at( startX + x + dx, startY + y + dy );
                            if ( dy == size ) {
                                color = darken( color, 110 );
                            }
                            else {
                                color = toColor( mood.wall.get( dy == 0 ? 0.8F : 0.5F - chance * 0.2F ) );
                            }
                        }
                    }
                }
            }
            else if ( kind < 20 && theme == Theme::CRYPT ) {
                // Bones.
                static const std::array<const char *, 6> skull{ ".WWWW.", "WWWWWw", "WkWkWw", "WWkWww", ".WWww.", ".k.k.." };
                const int32_t x = 8 + static_cast<int32_t>( getHash( pos.x, pos.y, 905 ) % 24 );
                const int32_t y = 10 + static_cast<int32_t>( getHash( pos.x, pos.y, 906 ) % 18 );
                for ( int32_t dy = 0; dy < 6; ++dy ) {
                    for ( int32_t dx = 0; dx < 6; ++dx ) {
                        const char symbol = skull[static_cast<size_t>( dy )][dx];
                        if ( symbol != '.' ) {
                            ground.at( startX + x + dx, startY + y + dy )
                                = symbol == 'W' ? makeColor( 206, 198, 172 ) : ( symbol == 'w' ? makeColor( 146, 134, 108 ) : makeColor( 26, 20, 16 ) );
                        }
                    }
                }
                for ( int32_t i = 0; i < 9; ++i ) {
                    ground.at( startX + x + i - 6, startY + y + 9 + i / 4 ) = i == 0 || i == 8 ? makeColor( 206, 198, 172 ) : makeColor( 160, 150, 122 );
                }
            }
        }
    }

    // ---------------------------------------------------------------- Events

    void View::Data::addParticles( const float x, const float y, const float z, const int32_t count, const float speed, const Color start, const Color end,
                                   const float life, const ParticleKind kind, const float gravity, const int32_t size )
    {
        constexpr size_t maxParticles{ 1500 };

        for ( int32_t i = 0; i < count && particles.size() < maxParticles; ++i ) {
            const float angle = effectRandom.get( 0.0F, 6.283F );
            const float power = speed * effectRandom.get( 0.3F, 1.0F );

            Particle particle;
            particle.x = x + effectRandom.get( -3.0F, 3.0F );
            particle.y = y + effectRandom.get( -2.0F, 2.0F );
            particle.z = z + effectRandom.get( -4.0F, 4.0F );
            particle.speedX = std::cos( angle ) * power;
            particle.speedY = std::sin( angle ) * power * 0.7F;
            particle.speedZ = speed * effectRandom.get( 0.1F, 1.1F );
            particle.gravity = gravity;
            particle.drag = 2.5F;
            particle.maxLife = life * effectRandom.get( 0.5F, 1.1F );
            particle.life = particle.maxLife;
            particle.start = start;
            particle.end = end;
            particle.kind = kind;
            particle.size = size > 1 ? effectRandom.getInt( 1, size ) : 1;
            particles.push_back( particle );
        }
    }

    void View::Data::addLabel( const float x, const float y, const std::string & text, const Color color, const bool isBig )
    {
        if ( text.empty() ) {
            return;
        }

        const fheroes2::Text line( text, isBig ? fheroes2::FontType::normalWhite() : fheroes2::FontType::smallWhite() );

        Label label;
        label.image.resize( line.width() + 4, line.height() + 6 );
        label.image.reset();
        line.draw( 2, 2, label.image );
        label.color = color;
        label.x = x;
        label.y = y;
        label.isBig = isBig;
        label.duration = isBig ? 1000 : 900;

        // Texts must not cover each other.
        for ( const Label & other : labels ) {
            if ( other.time < 350 && std::fabs( other.x - label.x ) < 40 && std::fabs( other.y - label.y ) < 11 ) {
                label.y = other.y - 13;
            }
        }

        labels.push_back( std::move( label ) );
    }

    void View::Data::addDamageLabel( const float x, const float y, const int32_t amount, const Color color, const bool isBig )
    {
        addLabel( x + effectRandom.get( -5.0F, 5.0F ), y, std::to_string( amount ), color, isBig );
        labels.back().duration = isBig ? 850 : 650;
    }

    void View::Data::startMove( Visual & visual, const Pos & from, const Pos & to, const int32_t kind )
    {
        const float targetX = getCenterX( to );
        const float targetY = getCenterY( to );

        if ( kind == 3 ) {
            visual.x = targetX;
            visual.y = targetY;
            visual.toX = targetX;
            visual.toY = targetY;
            visual.path.clear();
            visual.speed = 0;
            return;
        }

        if ( std::fabs( visual.toX - getCenterX( from ) ) + std::fabs( visual.toY - getCenterY( from ) ) > static_cast<float>( tileSize ) * 1.6F ) {
            // The previous place was unknown.
            visual.path.clear();
            visual.x = getCenterX( from );
            visual.y = getCenterY( from );
            visual.toX = visual.x;
            visual.toY = visual.y;
        }

        Waypoint point;
        point.x = targetX;
        point.y = targetY;
        point.kind = kind;
        point.length = std::max( std::hypot( targetX - visual.toX, targetY - visual.toY ), 1.0F );
        if ( kind != 0 ) {
            // Long flights take almost the same time as short ones.
            const float duration = std::clamp( point.length / static_cast<float>( tileSize ) * 48.0F, kind == 1 ? 110.0F : 75.0F, 200.0F );
            point.speed = point.length / duration;
        }

        if ( visual.path.empty() ) {
            // The next step is made with the other leg.
            visual.walked = std::round( visual.walked / static_cast<float>( tileSize ) ) * static_cast<float>( tileSize );
        }
        visual.path.push_back( point );

        if ( kind == 0 || kind == 1 ) {
            if ( targetX < visual.toX - 1 ) {
                visual.isLookingLeft = true;
            }
            else if ( targetX > visual.toX + 1 ) {
                visual.isLookingLeft = false;
            }
            // Walking interrupts gestures.
            visual.frames = nullptr;
        }

        visual.toX = targetX;
        visual.toY = targetY;
    }

    void View::Data::playEvent( const Event & event )
    {
        playEventSound( event, world );

        const float x = getCenterX( event.to );
        const float y = getCenterY( event.to );
        const bool isSeen = isVisible( event.to ) || isVisible( event.from );
        const Color color = getElementColor( event.element );

        Visual * visual = event.actorId != 0 ? getVisual( event.actorId ) : nullptr;

        switch ( event.type ) {
        case EventType::MOVE: {
            if ( visual == nullptr ) {
                break;
            }

            if ( event.value == 3 && isSeen ) {
                addParticles( visual->x, visual->y, 20, 26, 90, makeColor( 220, 170, 255 ), makeColor( 80, 30, 160 ), 0.5F, ParticleKind::SPARK, -40, 2 );
                addParticles( x, y, 20, 26, 90, makeColor( 220, 170, 255 ), makeColor( 80, 30, 160 ), 0.5F, ParticleKind::SPARK, -40, 2 );
                flashes.push_back( { x, y, 130, { 0.9F, 0.5F, 1.3F }, 0, 260 } );
                visual->spawnTime = 0;
            }

            startMove( *visual, event.from, event.to, event.value );

            if ( event.actorId == heroId ) {
                updateCells( false );
            }
            else if ( event.value == 2 ) {
                addParticles( visual->x, visual->y + 12, 0, 6, 50, makeColor( 170, 160, 150 ), makeColor( 80, 76, 72 ), 0.35F, ParticleKind::DUST, 60, 2 );
            }
            break;
        }
        case EventType::ATTACK: {
            blowFrom = event.from;
            if ( visual == nullptr ) {
                break;
            }

            const float dx = x - visual->toX;
            const float dy = y - visual->toY;
            const float length = std::max( std::hypot( dx, dy ), 1.0F );
            const CreatureImages & images = getCreatureImages( visual->actor.monsterId );
            const size_t direction = std::fabs( dy ) > std::fabs( dx ) * 1.2F ? ( dy < 0 ? 0 : 2 ) : 1;

            if ( std::fabs( dx ) > 1 ) {
                visual->isLookingLeft = dx < 0;
            }

            const bool isShooting = event.flag && !images.shooting[direction].empty();
            const std::vector<int32_t> & frames = isShooting ? images.shooting[direction] : images.melee[direction];
            if ( !frames.empty() ) {
                visual->frames = &frames;
                visual->frameTime = 0;
                visual->frameDuration = std::clamp( 230.0 / static_cast<double>( frames.size() ), 18.0, 60.0 );
            }

            const float power = event.flag ? -5.0F : ( visual->actor.isBoss ? 26.0F : 20.0F );
            visual->lungeX = dx / length * power;
            visual->lungeY = dy / length * power;
            visual->lungeTime = 0;
            break;
        }
        case EventType::PROJECTILE: {
            blowFrom = event.from;
            if ( !isSeen ) {
                break;
            }

            Flight flight;
            flight.kind = static_cast<Projectile>( event.value );
            flight.fromX = getCenterX( event.from );
            flight.fromY = getCenterY( event.from ) - 12;
            flight.toX = x;
            flight.toY = y - 12;
            const double distance = std::hypot( flight.toX - flight.fromX, flight.toY - flight.fromY ) / tileSize;
            flight.duration = std::clamp( distance * 26.0, 60.0, 150.0 );

            if ( flight.kind == Projectile::LIGHTNING ) {
                Bolt bolt;
                bolt.points = { { static_cast<int32_t>( flight.fromX ), static_cast<int32_t>( flight.fromY ) },
                                { static_cast<int32_t>( flight.toX ), static_cast<int32_t>( flight.toY ) } };
                bolt.duration = 170;
                bolt.color = getElementColor( Element::LIGHTNING );
                bolts.push_back( std::move( bolt ) );
                flashes.push_back( { x, y, 150, { 1.2F, 1.2F, 0.8F }, 0, 200 } );
                break;
            }

            flights.push_back( flight );
            break;
        }
        case EventType::HIT: {
            if ( visual == nullptr ) {
                break;
            }

            const bool isHero = event.actorId == heroId;
            visual->hp = std::max( visual->hp - event.value, 0 );

            if ( !isSeen && !isHero ) {
                break;
            }

            visual->flashTime = 110;
            visual->flashColor = event.element == Element::PHYSICAL || event.element == Element::HOLY ? makeColor( 255, 255, 255 ) : color;

            const float dx = x - getCenterX( blowFrom );
            const float dy = y - getCenterY( blowFrom );
            const float length = std::hypot( dx, dy );
            if ( length > 1 && length < static_cast<float>( tileSize ) * 9 ) {
                visual->recoilX = dx / length * ( event.flag ? 14.0F : 9.0F );
                visual->recoilY = dy / length * ( event.flag ? 14.0F : 9.0F );
                visual->recoilTime = 0;
            }

            const CreatureImages & images = getCreatureImages( visual->actor.monsterId );
            if ( !images.wince.empty() && visual->lungeTime < 0 && visual->hp > 0 ) {
                visual->frames = &images.wince;
                visual->frameTime = 0;
                visual->frameDuration = std::clamp( 200.0 / static_cast<double>( images.wince.size() ), 20.0, 70.0 );
            }

            const int32_t count = event.flag ? 22 : 11;
            if ( event.element == Element::PHYSICAL ) {
                const bool isDead = theme == Theme::CRYPT && !isHero;
                addParticles( x, y - 6, 18, count, event.flag ? 170.0F : 120.0F, isDead ? makeColor( 226, 216, 190 ) : makeColor( 220, 30, 26 ),
                              isDead ? makeColor( 110, 100, 84 ) : makeColor( 96, 0, 4 ), 0.45F, ParticleKind::DUST, 420, 3 );
                addParticles( x, y - 6, 20, 5, 150, makeColor( 255, 250, 220 ), makeColor( 255, 170, 60 ), 0.16F, ParticleKind::SPARK, 0, 2 );
            }
            else {
                addParticles( x, y - 4, 18, count + 5, 120, color, darken( color, 90 ), 0.5F, ParticleKind::SPARK, -30, 2 );
                flashes.push_back(
                    { x, y, 95,
                      Rgb{ static_cast<float>( getRed( color ) ), static_cast<float>( getGreen( color ) ), static_cast<float>( getBlue( color ) ) } * ( 1.0F / 255.0F ),
                      0, 180 } );
            }

            const CreatureImages & size = images;
            const float labelY = y - static_cast<float>( std::min( size.height, 110 ) ) + 12;
            if ( isHero ) {
                addDamageLabel( x, labelY, event.value, makeColor( 255, 70, 60 ), true );
                hurtPower = 1;
                shakePower = std::max( shakePower, 5.0 );
            }
            else {
                addDamageLabel( x, labelY, event.value,
                                event.flag ? makeColor( 255, 210, 60 ) : ( event.element == Element::PHYSICAL ? makeColor( 255, 255, 255 ) : color ),
                                event.flag || event.value >= 4 );
                shakePower = std::max( shakePower, event.flag ? 4.0 : 1.6 );
            }
            break;
        }
        case EventType::DODGE:
            if ( visual != nullptr ) {
                visual->recoilX = event.to.x >= blowFrom.x ? 12.0F : -12.0F;
                visual->recoilY = -4;
                visual->recoilTime = 0;
                addLabel( x, y - 50, _( "Miss" ), makeColor( 190, 200, 220 ), false );
            }
            break;
        case EventType::DEATH:
        case EventType::HERO_DIED: {
            if ( visual == nullptr ) {
                break;
            }

            const CreatureImages & images = getCreatureImages( visual->actor.monsterId );
            visual->hp = 0;
            visual->deathTime = 0;
            visual->frameTime = 0;
            visual->frames = images.death.empty() ? nullptr : &images.death;
            visual->frameDuration = images.death.empty() ? 60 : std::clamp( 420.0 / static_cast<double>( images.death.size() ), 35.0, 90.0 );

            if ( !isSeen ) {
                break;
            }

            addParticles( x, y, 14, 14, 110, makeColor( 200, 190, 176 ), makeColor( 60, 56, 54 ), 0.5F, ParticleKind::DUST, 240, 3 );

            if ( event.type == EventType::HERO_DIED ) {
                shakePower = 9;
                slowTime = 700;
                hurtPower = 1.6F;
            }
            else if ( visual->actor.isBoss ) {
                shakePower = 14;
                slowTime = 900;
                visual->frameDuration = 90;
                flashes.push_back( { x, y, 520, { 1.9F, 1.6F, 1.0F }, 0, 900 } );
                waves.push_back( { x, y, 260, makeColor( 255, 230, 160 ), 0, 650 } );
                addParticles( x, y, 30, 130, 320, makeColor( 255, 240, 170 ), makeColor( 220, 70, 20 ), 1.2F, ParticleKind::SPARK, 120, 3 );
                for ( int32_t i = 0; i < 5; ++i ) {
                    Animation animation;
                    animation.icnId = ICN::FIREBAL2;
                    animation.x = x + effectRandom.get( -50, 50 );
                    animation.y = y - 20 + effectRandom.get( -40, 30 );
                    animation.time = -90.0 * i;
                    animation.frameCount = 12;
                    animations.push_back( animation );
                }
            }
            else {
                shakePower = std::max( shakePower, visual->actor.isElite ? 6.0 : 2.6 );
            }
            break;
        }
        case EventType::HEAL:
            if ( visual != nullptr ) {
                visual->hp = std::min( visual->hp + event.value, visual->maxHp );
                if ( isSeen ) {
                    addParticles( x, y + 6, 10, 16, 40, makeColor( 180, 255, 140 ), makeColor( 40, 150, 50 ), 0.8F, ParticleKind::SPARK, -90, 2 );
                    addDamageLabel( x, y - 52, event.value, makeColor( 130, 240, 100 ), true );
                    flashes.push_back( { x, y, 90, { 0.4F, 1.0F, 0.4F }, 0, 350 } );
                }
            }
            break;
        case EventType::EXPLOSION: {
            blowFrom = event.to;
            const float radius = std::max( static_cast<float>( event.value ), 1.0F );
            bool isBig = event.tiles.size() > 9;

            Animation animation;
            animation.x = x;
            animation.y = y - 8;
            animation.frameDuration = 34;
            switch ( event.element ) {
            case Element::ICE:
                animation.icnId = ICN::ICECLOUD;
                break;
            case Element::LIGHTNING:
                animation.icnId = ICN::ELECTRIC;
                break;
            case Element::POISON:
                animation.icnId = ICN::LICHCLOD;
                animation.tint = makeColor( 120, 230, 60 );
                break;
            case Element::HOLY:
                animation.icnId = ICN::MAGIC07;
                isBig = true;
                break;
            default:
                animation.icnId = isBig ? ICN::FIREBAL2 : ICN::FIREBALL;
                animation.tint = makeColor( 255, 176, 60 );
                break;
            }
            animation.frameCount = static_cast<int32_t>( Assets::getImageCount( animation.icnId ) );
            animations.push_back( animation );

            const Rgb light
                = Rgb{ static_cast<float>( getRed( color ) ), static_cast<float>( getGreen( color ) ), static_cast<float>( getBlue( color ) ) } * ( 1.7F / 255.0F );
            flashes.push_back( { x, y, 190 + radius * 50, light, 0, 330 } );
            waves.push_back( { x, y, ( radius + 0.7F ) * static_cast<float>( tileSize ), color, 0, 230 } );
            addParticles( x, y, 10, isBig ? 60 : 36, 260, addLight( color, makeColor( 90, 90, 90 ), 256 ), darken( color, 90 ), 0.6F, ParticleKind::SPARK, 260, 3 );
            addParticles( x, y, 6, 18, 140, makeColor( 120, 112, 106 ), makeColor( 40, 38, 38 ), 0.8F, ParticleKind::DUST, 60, 3 );
            shakePower = std::max( shakePower, isBig ? 9.0 : 7.0 );

            // Black marks stay on the floor.
            if ( event.element == Element::FIRE || event.element == Element::PHYSICAL ) {
                for ( const Pos & pos : event.tiles ) {
                    if ( !isInside( pos ) || getType( pos ) != TileType::FLOOR || isGroundReady[getIndex( pos )] == 0 ) {
                        continue;
                    }
                    for ( int32_t py = 0; py < tileSize - wallLift; ++py ) {
                        for ( int32_t px = 0; px < tileSize; ++px ) {
                            const float distance = std::hypot( static_cast<float>( pos.x * tileSize + px ) - x, static_cast<float>( pos.y * tileSize + py ) - y )
                                                   / ( static_cast<float>( tileSize ) * ( radius + 0.4F ) );
                            const float noise = getNoise( px / 2, py / 2, pos.x * 7 + pos.y );
                            if ( distance < 0.55F + noise * 0.45F ) {
                                Color & target = ground.at( pos.x * tileSize + px, pos.y * tileSize + py );
                                target = darken( target, static_cast<uint32_t>( 120 + 120 * std::min( distance, 1.0F ) ) );
                            }
                        }
                    }
                }
            }
            break;
        }
        case EventType::LIGHTNING: {
            Bolt bolt;
            for ( const Pos & pos : event.tiles ) {
                bolt.points.push_back( { static_cast<int32_t>( getCenterX( pos ) ), static_cast<int32_t>( getCenterY( pos ) ) - 14 } );
                flashes.push_back( { getCenterX( pos ), getCenterY( pos ), 130, { 1.0F, 1.1F, 1.3F }, 0, 220 } );
                addParticles( getCenterX( pos ), getCenterY( pos ), 14, 7, 130, makeColor( 255, 255, 220 ), makeColor( 90, 130, 255 ), 0.3F, ParticleKind::SPARK, 0, 2 );
            }
            bolt.duration = 230;
            bolt.color = makeColor( 170, 210, 255 );
            if ( bolt.points.size() > 1 ) {
                bolts.push_back( std::move( bolt ) );
            }
            shakePower = std::max( shakePower, 3.0 );
            break;
        }
        case EventType::STATUS: {
            if ( visual == nullptr || !isSeen ) {
                break;
            }

            const Status status = static_cast<Status>( event.value );
            if ( event.value >= 0 && event.value < static_cast<int32_t>( Status::COUNT ) ) {
                visual->actor[status] = std::max<int16_t>( visual->actor[status], 1 );
            }

            Color statusColor = makeColor( 255, 255, 255 );
            switch ( status ) {
            case Status::STUN:
                statusColor = makeColor( 255, 226, 80 );
                break;
            case Status::FROZEN:
                statusColor = getElementColor( Element::ICE );
                break;
            case Status::BURNING:
                statusColor = getElementColor( Element::FIRE );
                break;
            case Status::POISON:
                statusColor = getElementColor( Element::POISON );
                break;
            case Status::FEAR:
                statusColor = makeColor( 180, 130, 230 );
                break;
            case Status::CHARM:
                statusColor = makeColor( 255, 130, 170 );
                break;
            case Status::MARK:
                statusColor = makeColor( 230, 50, 40 );
                break;
            default:
                break;
            }
            addParticles( x, y, 24, 12, 70, statusColor, darken( statusColor, 100 ), 0.5F, ParticleKind::SPARK, -30, 2 );
            break;
        }
        case EventType::SPAWN: {
            if ( visual == nullptr ) {
                const Actor * actor = world.getActorById( event.actorId );
                if ( actor == nullptr ) {
                    break;
                }
                visual = &addVisual( *actor );
                // It could have moved after it appeared.
                visual->x = x;
                visual->y = y;
                visual->toX = x;
                visual->toY = y;
            }
            visual->spawnTime = 0;

            if ( isSeen ) {
                addParticles( x, y + 6, 4, 22, 90, makeColor( 190, 150, 230 ), makeColor( 50, 24, 80 ), 0.6F, ParticleKind::SPARK, -60, 2 );
                addParticles( x, y + 6, 4, 14, 80, makeColor( 120, 112, 120 ), makeColor( 50, 46, 54 ), 0.6F, ParticleKind::DUST, -10, 3 );
                flashes.push_back( { x, y, 110, { 0.7F, 0.4F, 1.0F }, 0, 300 } );
            }
            break;
        }
        case EventType::PICKUP: {
            pickups.erase( std::remove_if( pickups.begin(), pickups.end(), [&event]( const Pickup & pickup ) { return pickup.pos == event.to; } ), pickups.end() );

            const bool isArtifact = event.itemId > 0;
            const PickupType type = static_cast<PickupType>( event.value );
            Color sparkle = makeColor( 255, 226, 100 );
            if ( type == PickupType::HEART ) {
                sparkle = makeColor( 255, 90, 100 );
            }
            else if ( type == PickupType::OIL ) {
                sparkle = makeColor( 255, 160, 50 );
            }
            else if ( type == PickupType::CONSUMABLE ) {
                sparkle = makeColor( 170, 230, 255 );
            }
            addParticles( x, y, 10, isArtifact ? 60 : 14, isArtifact ? 170.0F : 80.0F, addLight( sparkle, makeColor( 60, 60, 60 ), 256 ), darken( sparkle, 110 ),
                          isArtifact ? 1.0F : 0.5F, ParticleKind::SPARK, isArtifact ? 60.0F : -20.0F, 2 );
            if ( isArtifact ) {
                waves.push_back( { x, y, 110, sparkle, 0, 420 } );
                flashes.push_back( { x, y, 260, { 1.5F, 1.2F, 0.6F }, 0, 700 } );
            }
            break;
        }
        case EventType::ITEM_POWER:
            if ( isSeen ) {
                addParticles( x, y, 26, 7, 50, makeColor( 255, 240, 170 ), makeColor( 190, 120, 30 ), 0.45F, ParticleKind::SPARK, -50, 1 );
            }
            break;
        case EventType::DOORS:
            for ( const Pos & pos : event.tiles ) {
                if ( isInside( pos ) ) {
                    cells[getIndex( pos )].type = event.flag ? TileType::CLOSED_BARS : TileType::DOORWAY;
                    if ( isVisible( pos ) ) {
                        addParticles( getCenterX( pos ), getCenterY( pos ) + 8, 2, 10, 60, makeColor( 170, 160, 150 ), makeColor( 70, 66, 62 ), 0.4F, ParticleKind::DUST,
                                      80, 2 );
                    }
                }
            }
            shakePower = std::max( shakePower, 3.0 );
            break;
        case EventType::WALL_BROKEN: {
            if ( isInside( event.to ) ) {
                cells[getIndex( event.to )].type = world.floor.at( event.to ).type;
                for ( int32_t dy = -1; dy <= 1; ++dy ) {
                    for ( int32_t dx = -1; dx <= 1; ++dx ) {
                        const Pos pos{ event.to.x + dx, event.to.y + dy };
                        if ( isInside( pos ) ) {
                            isGroundReady[getIndex( pos )] = 0;
                        }
                    }
                }
                masks.clear();
            }
            addParticles( x, y, 20, 40, 190, toColor( getMood( theme ).wall.bright ), toColor( getMood( theme ).wall.dark ), 0.8F, ParticleKind::DUST, 420, 4 );
            shakePower = std::max( shakePower, 7.0 );
            break;
        }
        case EventType::FLOATING_TEXT:
            addLabel( x, y - 46, _( event.text ), makeColor( 255, 236, 170 ), false );
            break;
        case EventType::ABILITY:
            if ( visual != nullptr ) {
                waves.push_back( { visual->x, visual->y, 70, makeColor( 170, 210, 255 ), 0, 260 } );
                flashes.push_back( { visual->x, visual->y, 170, { 0.6F, 0.8F, 1.2F }, 0, 300 } );
                addParticles( visual->x, visual->y, 18, 18, 130, makeColor( 220, 240, 255 ), makeColor( 60, 90, 200 ), 0.4F, ParticleKind::SPARK, 0, 2 );
            }
            break;
        case EventType::ROOM_CLEARED: {
            const Visual * hero = getVisual( heroId );
            if ( hero != nullptr ) {
                waves.push_back( { hero->x, hero->y, 240, makeColor( 255, 220, 110 ), 0, 600 } );
                flashes.push_back( { hero->x, hero->y, 380, { 1.1F, 0.9F, 0.5F }, 0, 700 } );
            }
            break;
        }
        case EventType::TORCH: {
            const Visual * hero = getVisual( heroId );
            if ( hero != nullptr && event.flag ) {
                flashes.push_back( { hero->x, hero->y, 330, { 1.4F, 0.9F, 0.4F }, 0, 500 } );
                addParticles( flameX, flameY, 40, 40, 150, makeColor( 255, 230, 130 ), makeColor( 220, 60, 10 ), 0.7F, ParticleKind::SPARK, -60, 2 );
            }
            else if ( hero != nullptr ) {
                addParticles( flameX, flameY, 40, 20, 40, makeColor( 130, 130, 140 ), makeColor( 40, 40, 46 ), 1.2F, ParticleKind::DUST, -70, 3 );
            }
            break;
        }
        case EventType::BOSS_APPEARED:
            shakePower = 10;
            flashes.push_back( { x, y, 420, { 1.4F, 0.5F, 0.4F }, 0, 900 } );
            break;
        case EventType::SHAKE:
            shakePower = std::max( shakePower, std::clamp( static_cast<double>( event.value ), 4.0, 14.0 ) );
            break;
        case EventType::VICTORY: {
            const Visual * hero = getVisual( heroId );
            if ( hero != nullptr ) {
                flashes.push_back( { hero->x, hero->y, 700, { 1.6F, 1.4F, 0.9F }, 0, 1700 } );
                addParticles( hero->x, hero->y, 30, 160, 330, makeColor( 255, 240, 160 ), makeColor( 230, 120, 30 ), 1.6F, ParticleKind::SPARK, 140, 3 );
            }
            break;
        }
        default:
            break;
        }
    }

    void View::Data::playStep()
    {
        // Everything that was postponed must happen before the next step.
        std::vector<Event> postponed = std::exchange( delayedEvents, {} );
        for ( const Event & event : postponed ) {
            playEvent( event );
        }

        if ( queuePosition >= queue.size() ) {
            return;
        }

        const int32_t step = queue[queuePosition].step;

        double impact = 0;
        double tail = 0;

        for ( ; queuePosition < queue.size() && queue[queuePosition].step == step; ++queuePosition ) {
            const Event & event = queue[queuePosition];

            switch ( event.type ) {
            case EventType::ATTACK:
                playEvent( event );
                impact = std::max( impact, 40.0 );
                break;
            case EventType::PROJECTILE: {
                playEvent( event );

                const int32_t distance = getRange( event.from, event.to );
                if ( distance > 1 && !flights.empty() ) {
                    impact = std::max( impact, flights.back().duration );
                }
                break;
            }
            case EventType::MOVE:
                playEvent( event );
                tail = std::max( tail, event.value == 0 ? 30.0 : 60.0 );
                break;
            case EventType::HIT:
            case EventType::DODGE:
            case EventType::DEATH:
            case EventType::HERO_DIED:
            case EventType::EXPLOSION:
            case EventType::LIGHTNING:
            case EventType::STATUS:
            case EventType::WALL_BROKEN:
            case EventType::FLOATING_TEXT:
                if ( event.type == EventType::HIT ) {
                    tail = std::max( tail, 25.0 );
                }
                else if ( event.type == EventType::EXPLOSION || event.type == EventType::LIGHTNING ) {
                    tail = std::max( tail, 60.0 );
                }

                if ( impact > 0 && !isSkipping ) {
                    delayedEvents.push_back( event );
                }
                else {
                    playEvent( event );
                }
                break;
            default:
                playEvent( event );
                break;
            }
        }

        delayedTime = impact * timeScale;
        stepTime = ( impact + tail ) * timeScale;
    }

    void View::Data::playEverything()
    {
        isSkipping = true;
        while ( queuePosition < queue.size() || !delayedEvents.empty() ) {
            playStep();
        }
        isSkipping = false;

        queue.clear();
        queuePosition = 0;
        stepTime = 0;
        if ( !isSynchronized ) {
            synchronize();
        }
    }

    void View::Data::updateQueue( const double deltaTime )
    {
        double timeLeft = deltaTime;

        // Several short steps can happen during one frame.
        while ( queuePosition < queue.size() || !delayedEvents.empty() || stepTime > 0 ) {
            if ( !delayedEvents.empty() ) {
                if ( delayedTime > timeLeft ) {
                    delayedTime -= timeLeft;
                    stepTime -= timeLeft;
                    return;
                }

                std::vector<Event> events = std::exchange( delayedEvents, {} );
                for ( const Event & event : events ) {
                    playEvent( event );
                }
            }

            if ( stepTime > timeLeft ) {
                stepTime -= timeLeft;
                delayedTime = std::max( delayedTime - timeLeft, 0.0 );
                return;
            }

            timeLeft -= std::max( stepTime, 0.0 );
            stepTime = 0;

            if ( queuePosition >= queue.size() ) {
                break;
            }
            playStep();
        }

        queue.clear();
        queuePosition = 0;

        if ( !isSynchronized ) {
            synchronize();
        }
    }

    // ---------------------------------------------------------------- Movement in time

    void View::Data::moveVisual( Visual & visual, const double deltaTime )
    {
        if ( visual.path.empty() ) {
            visual.speed = 0;
            visual.restTime += deltaTime;
            return;
        }
        visual.restTime = 0;

        constexpr float usualSpeed{ static_cast<float>( tileSize / stepDuration ) };
        // The creature starts to slow down here. If the next step begins before this moment then the speed never changes.
        constexpr float brakeDistance{ 9 };

        // Small parts of time make the result independent of the frame rate.
        double timeLeft = deltaTime;
        while ( timeLeft > 0 && !visual.path.empty() ) {
            const float part = static_cast<float>( std::min( timeLeft, 2.0 ) );
            timeLeft -= 2.0;

            const Waypoint point = visual.path.front();
            const float dx = point.x - visual.x;
            const float dy = point.y - visual.y;
            const float distance = std::hypot( dx, dy );

            float speed = 0;
            if ( point.kind == 0 ) {
                float wayLeft = distance;
                for ( size_t i = 1; i < visual.path.size(); ++i ) {
                    wayLeft += visual.path[i].length;
                }

                // A bit slower than the turns, so the creature does not arrive before the next step. If it is late, it runs.
                float target = usualSpeed * std::clamp( 1.0F + ( wayLeft - brakeDistance - static_cast<float>( tileSize ) ) / 70.0F, 0.97F, 3.5F );
                if ( wayLeft < brakeDistance ) {
                    target = usualSpeed * std::max( wayLeft / brakeDistance, 0.16F );
                }

                if ( nextStepTime >= 0 && visual.actor.id == heroId && wayLeft < static_cast<float>( tileSize ) ) {
                    // The next step is already known. The hero must still be on his way at that moment, otherwise he would stop on every tile.
                    constexpr float reserve{ 25 };
                    const double timeToStep = std::max( nextStepTime - ( deltaTime - timeLeft - 2.0 ), 0.0 );
                    target = std::min( usualSpeed * 0.97F, std::max( wayLeft / ( static_cast<float>( timeToStep ) + reserve ), usualSpeed * 0.3F ) );
                }

                // The first moment of the step is a bit slower.
                visual.speed = std::max( visual.speed, usualSpeed * 0.4F );
                visual.speed = std::min( target, visual.speed + usualSpeed * part / 95.0F );
                speed = visual.speed;
            }
            else {
                speed = point.speed * ( 0.45F + 1.1F * std::min( distance / point.length, 1.0F ) );
                visual.speed = usualSpeed;
            }

            const float step = speed * part;
            if ( step >= distance ) {
                visual.x = point.x;
                visual.y = point.y;
                visual.walked += distance;
                visual.path.erase( visual.path.begin() );

                if ( visual.path.empty() ) {
                    visual.speed = 0;
                    land( visual );
                }
            }
            else {
                visual.x += dx / distance * step;
                visual.y += dy / distance * step;
                visual.walked += step;
            }
        }
    }

    void View::Data::land( const Visual & visual )
    {
        const Pos pos{ static_cast<int32_t>( visual.x ) / tileSize, static_cast<int32_t>( visual.y ) / tileSize };
        if ( isVisible( pos ) && !visual.actor.isFlying ) {
            const bool isWet = getType( pos ) == TileType::WATER;
            addParticles( visual.x, visual.y + 13, 0, isWet ? 9 : ( visual.actor.isBoss ? 12 : 3 ), isWet ? 70.0F : 34.0F,
                          isWet ? makeColor( 150, 210, 220 ) : makeColor( 150, 140, 128 ), isWet ? makeColor( 40, 90, 110 ) : makeColor( 70, 66, 60 ), 0.3F,
                          ParticleKind::DUST, isWet ? 300.0F : 40.0F, 2 );
        }
        if ( visual.actor.isBoss ) {
            shakePower = std::max( shakePower, 3.0 );
        }
    }

    void View::Data::updateVisuals( const double deltaTime )
    {
        const float seconds = static_cast<float>( deltaTime / 1000 );

        for ( Visual & visual : visuals ) {
            const CreatureImages & images = getCreatureImages( visual.actor.monsterId );

            visual.age += deltaTime;
            visual.flashTime = std::max( visual.flashTime - deltaTime, 0.0 );
            visual.shownHp += ( static_cast<float>( visual.hp ) - visual.shownHp ) * std::min( seconds * 9, 1.0F );

            moveVisual( visual, deltaTime );

            if ( visual.lungeTime >= 0 ) {
                visual.lungeTime += deltaTime;
                if ( visual.lungeTime > 190 ) {
                    visual.lungeTime = -1;
                }
            }
            if ( visual.recoilTime >= 0 ) {
                visual.recoilTime += deltaTime;
                if ( visual.recoilTime > 170 ) {
                    visual.recoilTime = -1;
                }
            }
            if ( visual.spawnTime >= 0 ) {
                visual.spawnTime += deltaTime;
                if ( visual.spawnTime > 320 ) {
                    visual.spawnTime = -1;
                }
            }

            if ( visual.deathTime >= 0 ) {
                visual.deathTime += deltaTime;
                visual.frameTime += deltaTime;
                continue;
            }

            if ( visual.frames != nullptr ) {
                visual.frameTime += deltaTime;
                if ( visual.frameTime >= visual.frameDuration * static_cast<double>( visual.frames->size() ) ) {
                    visual.frames = nullptr;
                    visual.gestureDelay = effectRandom.get( 1500, 6000 );
                }
            }
            else if ( !images.gestures.empty() && !visual.actor.has( Status::FROZEN ) ) {
                visual.gestureDelay -= deltaTime;
                if ( visual.gestureDelay <= 0 && ( visual.actor.isAwake || visual.actor.id == heroId ) ) {
                    visual.frames = &images.gestures[static_cast<size_t>( effectRandom.getInt( 0, static_cast<int32_t>( images.gestures.size() ) - 1 ) )];
                    visual.frameTime = 0;
                    visual.frameDuration = 95;
                }
            }

            // Everybody looks at the hero.
            if ( visual.actor.id != heroId && visual.actor.isAwake && visual.frames == nullptr && visual.path.empty() && World::isHostile( visual.actor ) ) {
                const float dx = getCenterX( world.hero.pos ) - visual.x;
                if ( std::fabs( dx ) > 6 ) {
                    visual.isLookingLeft = dx < 0;
                }
            }

            // Burning, poisoned and cursed creatures are visible from far away.
            const Pos place{ static_cast<int32_t>( visual.x ) / tileSize, static_cast<int32_t>( visual.y ) / tileSize };
            if ( isVisible( place ) ) {
                const float creatureHeight = static_cast<float>( images.height );
                if ( visual.actor.has( Status::BURNING ) && effectRandom.get( 0, 1 ) < seconds * 26 ) {
                    addParticles( visual.x + effectRandom.get( -12, 12 ), visual.y + 6, effectRandom.get( 0, creatureHeight * 0.7F ), 1, 26, makeColor( 255, 210, 90 ),
                                  makeColor( 200, 40, 8 ), 0.55F, ParticleKind::SPARK, -120, 3 );
                }
                if ( visual.actor.has( Status::POISON ) && effectRandom.get( 0, 1 ) < seconds * 9 ) {
                    addParticles( visual.x + effectRandom.get( -12, 12 ), visual.y + 6, effectRandom.get( 4, creatureHeight * 0.8F ), 1, 14, makeColor( 160, 230, 90 ),
                                  makeColor( 40, 110, 30 ), 0.7F, ParticleKind::SPARK, -46, 2 );
                }
                if ( visual.actor.isElite && effectRandom.get( 0, 1 ) < seconds * 10 ) {
                    addParticles( visual.x + effectRandom.get( -14, 14 ), visual.y + 8, 2, 1, 14, makeColor( 255, 214, 110 ), makeColor( 170, 60, 20 ), 0.7F,
                                  ParticleKind::SPARK, -90, 2 );
                }
            }
        }

        // The dead stay on the floor.
        for ( const Visual & visual : visuals ) {
            const CreatureImages & images = getCreatureImages( visual.actor.monsterId );
            const double duration = std::max( visual.frameDuration * static_cast<double>( images.death.size() ), 200.0 );
            if ( visual.deathTime > duration + 40 && visual.actor.id != heroId && !images.death.empty() && !visual.actor.isGhost
                 && !isWallType( getType( { static_cast<int32_t>( visual.toX ) / tileSize, static_cast<int32_t>( visual.toY ) / tileSize } ) )
                 && getType( { static_cast<int32_t>( visual.toX ) / tileSize, static_cast<int32_t>( visual.toY ) / tileSize } ) != TileType::CHASM ) {
                remains.push_back( { visual.actor.monsterId, images.death.back(), visual.toX, visual.toY, visual.isLookingLeft, 0 } );
            }
        }

        visuals.erase( std::remove_if( visuals.begin(), visuals.end(),
                                       []( const Visual & visual ) {
                                           if ( visual.deathTime < 0 || visual.actor.id == heroId ) {
                                               return false;
                                           }
                                           const size_t frameCount = getCreatureImages( visual.actor.monsterId ).death.size();
                                           return visual.deathTime > std::max( visual.frameDuration * static_cast<double>( frameCount ), 200.0 ) + 40;
                                       } ),
                       visuals.end() );

        constexpr size_t maxRemains{ 40 };
        for ( Remains & remain : remains ) {
            remain.age += deltaTime;
        }
        if ( remains.size() > maxRemains ) {
            remains.erase( remains.begin(), remains.begin() + static_cast<ptrdiff_t>( remains.size() - maxRemains ) );
        }
    }

    void View::Data::updateEffects( const double deltaTime )
    {
        const float seconds = static_cast<float>( deltaTime / 1000 );

        for ( Particle & particle : particles ) {
            particle.life -= seconds;
            particle.x += particle.speedX * seconds;
            particle.y += particle.speedY * seconds;
            particle.z += particle.speedZ * seconds;
            particle.speedZ -= particle.gravity * seconds;
            const float drag = std::max( 1.0F - particle.drag * seconds, 0.0F );
            particle.speedX *= drag;
            particle.speedY *= drag;
            if ( particle.z < 0 ) {
                particle.z = 0;
                particle.speedZ = -particle.speedZ * 0.35F;
                particle.speedX *= 0.6F;
                particle.speedY *= 0.6F;
            }
        }

        const auto clean = []( auto & effects ) {
            effects.erase( std::remove_if( effects.begin(), effects.end(), []( const auto & effect ) { return effect.time >= effect.duration; } ), effects.end() );
        };

        particles.erase( std::remove_if( particles.begin(), particles.end(), []( const Particle & particle ) { return particle.life <= 0; } ), particles.end() );

        for ( Flight & flight : flights ) {
            flight.time += deltaTime;

            // The trail.
            const float progress = static_cast<float>( std::min( flight.time / flight.duration, 1.0 ) );
            const float x = flight.fromX + ( flight.toX - flight.fromX ) * progress;
            const float y = flight.fromY + ( flight.toY - flight.fromY ) * progress;
            switch ( flight.kind ) {
            case Projectile::FIREBALL:
                addParticles( x, y + 8, 8, 4, 30, makeColor( 255, 220, 110 ), makeColor( 200, 40, 10 ), 0.3F, ParticleKind::SPARK, -30, 3 );
                break;
            case Projectile::MAGIC:
                addParticles( x, y + 8, 8, 3, 22, makeColor( 200, 220, 255 ), makeColor( 80, 60, 220 ), 0.3F, ParticleKind::SPARK, 0, 2 );
                break;
            case Projectile::ICE:
                addParticles( x, y + 8, 8, 3, 22, makeColor( 230, 255, 255 ), makeColor( 60, 140, 170 ), 0.3F, ParticleKind::SPARK, 40, 2 );
                break;
            default:
                break;
            }
        }
        clean( flights );

        for ( Bolt & bolt : bolts ) {
            bolt.time += deltaTime;
        }
        clean( bolts );
        for ( Flash & flash : flashes ) {
            flash.time += deltaTime;
        }
        clean( flashes );
        for ( Wave & wave : waves ) {
            wave.time += deltaTime;
        }
        clean( waves );
        for ( Label & label : labels ) {
            label.time += deltaTime;
        }
        clean( labels );

        for ( Animation & animation : animations ) {
            animation.time += deltaTime;
        }
        animations.erase( std::remove_if( animations.begin(), animations.end(),
                                          []( const Animation & animation ) { return animation.time >= animation.frameDuration * animation.frameCount; } ),
                          animations.end() );

        flameTime += deltaTime;
        while ( flameTime > 42 ) {
            flameTime -= 42;
            for ( Flame & flame : torchFlames ) {
                flame.update();
            }
        }

        // Smooth changes of tiles.
        const float sightSpeed = std::min( seconds * 11, 1.0F );
        for ( size_t i = 0; i < cells.size(); ++i ) {
            const Cell & cell = cells[i];
            visibility[i] += ( ( cell.isVisible ? 1.0F : 0.0F ) - visibility[i] ) * sightSpeed;
            exploration[i] += ( ( cell.isExplored ? 1.0F : 0.0F ) - exploration[i] ) * sightSpeed;

            if ( cell.type == TileType::SPIKES ) {
                const Pos pos{ static_cast<int32_t>( i ) % width, static_cast<int32_t>( i ) / width };
                spikes[i] += ( ( world.areSpikesUp( pos ) ? 1.0F : 0.0F ) - spikes[i] ) * std::min( seconds * 24, 1.0F );
            }
            else if ( cell.type == TileType::CLOSED_BARS || cell.type == TileType::DOORWAY ) {
                bars[i] += ( ( cell.type == TileType::CLOSED_BARS ? 1.0F : 0.0F ) - bars[i] ) * std::min( seconds * 16, 1.0F );
            }

            if ( !cell.isVisible ) {
                continue;
            }

            const float x = static_cast<float>( ( static_cast<int32_t>( i ) % width ) * tileSize + tileSize / 2 );
            const float y = static_cast<float>( ( static_cast<int32_t>( i ) / width ) * tileSize + tileSize / 2 );
            if ( cell.torch == WallTorch::BURNING && effectRandom.get( 0, 1 ) < seconds * 3 ) {
                addParticles( x, y + 18, 34, 1, 24, makeColor( 255, 220, 110 ), makeColor( 200, 50, 8 ), 0.9F, ParticleKind::SPARK, -40, 1 );
            }
            if ( cell.fire > 0 && effectRandom.get( 0, 1 ) < seconds * 5 ) {
                addParticles( x + effectRandom.get( -14, 14 ), y + 8, 14, 1, 24, makeColor( 255, 220, 110 ), makeColor( 200, 50, 8 ), 0.9F, ParticleKind::SPARK, -80, 2 );
            }
            if ( cell.poison > 0 && effectRandom.get( 0, 1 ) < seconds * 6 ) {
                addParticles( x + effectRandom.get( -18, 18 ), y + effectRandom.get( -12, 16 ), 4, 1, 10, makeColor( 150, 220, 80 ), makeColor( 40, 100, 30 ), 1.1F,
                              ParticleKind::SPARK, -22, 3 );
            }
        }

        // The air is never empty: slow dust in the light of the torch, embers in the furnace.
        if ( particles.size() < 1200 && effectRandom.get( 0, 1 ) < seconds * 14 ) {
            const Visual * hero = getVisual( heroId );
            if ( hero != nullptr ) {
                Particle particle;
                particle.x = hero->x + effectRandom.get( -260, 260 );
                particle.y = hero->y + effectRandom.get( -190, 190 );
                const Pos pos{ static_cast<int32_t>( particle.x ) / tileSize, static_cast<int32_t>( particle.y ) / tileSize };
                if ( isVisible( pos ) && !isWallType( getType( pos ) ) ) {
                    const bool isHot = theme == Theme::FURNACE;
                    particle.z = effectRandom.get( 4, 40 );
                    particle.speedX = effectRandom.get( -9, 9 );
                    particle.speedY = effectRandom.get( -5, 5 );
                    particle.speedZ = isHot ? effectRandom.get( 10, 34 ) : effectRandom.get( -3, 5 );
                    particle.maxLife = effectRandom.get( 1.2F, 3.0F );
                    particle.life = particle.maxLife;
                    particle.start = isHot ? makeColor( 255, 150, 50 ) : makeColor( 96, 84, 62 );
                    particle.end = isHot ? makeColor( 120, 20, 6 ) : makeColor( 20, 18, 14 );
                    particles.push_back( particle );
                }
            }
        }
    }

    void View::Data::updateCamera( const double deltaTime )
    {
        const Visual * hero = getVisual( heroId );
        const double heroX = hero != nullptr ? static_cast<double>( hero->x ) : cameraX;
        const double heroY = hero != nullptr ? static_cast<double>( hero->y ) : cameraY;

        if ( !isCameraReady ) {
            cameraX = heroX;
            cameraY = heroY;
            cameraSpeedX = 0;
            cameraSpeedY = 0;
            lookX = 0;
            lookY = 0;
            flameX = static_cast<float>( heroX );
            flameY = static_cast<float>( heroY );
            isCameraReady = true;
        }

        // The camera looks forward while the hero walks. This shift changes slowly.
        const bool isWalking = hero != nullptr && !hero->path.empty();
        const double lookSpeed = 1.0 - std::exp( -deltaTime / 420.0 );
        lookX += ( ( isWalking ? world.hero.facing.x * 30.0 : 0.0 ) - lookX ) * lookSpeed;
        lookY += ( ( isWalking ? world.hero.facing.y * 22.0 : 0.0 ) - lookY ) * lookSpeed;

        // A critically damped spring: the exact solution does not depend on the frame rate and never goes too far.
        const auto follow = [deltaTime]( double & position, double & speed, const double target ) {
            constexpr double stiffness{ 1.0 / 95.0 };
            const double difference = position - target;
            const double change = ( speed + stiffness * difference ) * deltaTime;
            const double decay = std::exp( -stiffness * deltaTime );
            position = target + ( difference + change ) * decay;
            speed = ( speed - stiffness * change ) * decay;
        };
        follow( cameraX, cameraSpeedX, heroX + lookX );
        follow( cameraY, cameraSpeedY, heroY + lookY );

        double shakeX = 0;
        double shakeY = 0;
        if ( shakePower > 0.3 ) {
            shakeX = std::sin( time * 0.071 ) * shakePower;
            shakeY = std::cos( time * 0.093 ) * shakePower * 0.8;
        }

        viewX = cameraX + shakeX - outputWidth / 2.0 / scale;
        viewY = cameraY + shakeY - outputHeight / 2.0 / scale - 6;
        originX = toScreenX( 0 );
        originY = toScreenY( 0 );
        left = static_cast<int32_t>( std::floor( -static_cast<double>( originX ) / scale ) );
        top = static_cast<int32_t>( std::floor( -static_cast<double>( originY ) / scale ) );

        shakePower *= std::exp( -deltaTime / 110.0 );

        // The torch.
        const bool isBurning = world.torch > 0 && world.state != RunState::DEAD;
        const double radius = world.getLightRadius();
        const double radiusSpeed = 1.0 - std::exp( -deltaTime / 260.0 );
        torchRadius += ( radius - torchRadius ) * radiusSpeed;
        torchPower += ( ( isBurning ? 1.0 : ( world.state == RunState::DEAD ? 0.35 : 0.42 ) ) - torchPower ) * radiusSpeed;

        // A sum of several slow waves looks like a living flame.
        flicker = 1.0 + 0.030 * std::sin( time * 0.0113 ) + 0.026 * std::sin( time * 0.0271 + 1.3 ) + 0.020 * std::sin( time * 0.0531 + 0.4 )
                  + 0.022 * ( static_cast<double>( getSmoothNoise( static_cast<float>( std::fmod( time / 60, 1024.0 ) ), 0.5F, 1024, 5 ) ) - 0.5 );
        if ( world.torch > 0 && world.torch < 20 ) {
            // It is about to go out.
            flicker -= std::max( 0.0, std::sin( time * 0.009 ) * std::sin( time * 0.0231 ) ) * 0.22;
        }

        hurtPower = std::max( hurtPower - static_cast<float>( deltaTime / 420 ), 0.0F );

        if ( hero != nullptr ) {
            const float side = hero->isLookingLeft ? 17.0F : -17.0F;
            const float flameSpeed = static_cast<float>( 1.0 - std::exp( -deltaTime / 75.0 ) );
            flameX += ( hero->x + side + static_cast<float>( std::sin( time * 0.0021 ) * 2.5 ) - flameX ) * flameSpeed;
            flameY += ( hero->y - flameY ) * flameSpeed;
            if ( isBurning && effectRandom.get( 0, 1 ) < static_cast<float>( deltaTime / 1000 ) * 5 ) {
                addParticles( flameX, flameY + 1, 52, 1, 20, makeColor( 255, 226, 120 ), makeColor( 210, 60, 10 ), 0.7F, ParticleKind::SPARK, -50, 1 );
            }
        }
    }

    // ---------------------------------------------------------------- Light

    const LightMask & View::Data::getMask( const Pos & pos, const int32_t radius )
    {
        const int32_t key = ( pos.y * width + pos.x ) * 16 + radius;
        const auto [iter, isNew] = masks.try_emplace( key );
        LightMask & mask = iter->second;
        if ( !isNew ) {
            return mask;
        }

        mask.left = pos.x - radius;
        mask.top = pos.y - radius;
        mask.size = radius * 2 + 1;
        mask.values.assign( static_cast<size_t>( mask.size ) * static_cast<size_t>( mask.size ), 0.0F );

        for ( int32_t y = 0; y < mask.size; ++y ) {
            for ( int32_t x = 0; x < mask.size; ++x ) {
                const Pos target{ mask.left + x, mask.top + y };

                // Walk along the line, walls are lit but the light does not go through them.
                const int32_t steps = std::max( std::abs( target.x - pos.x ), std::abs( target.y - pos.y ) ) * 2;
                bool isLit = true;
                for ( int32_t i = 1; i < steps && isLit; ++i ) {
                    const Pos point{ static_cast<int32_t>( std::lround( pos.x + static_cast<double>( target.x - pos.x ) * i / steps ) ),
                                     static_cast<int32_t>( std::lround( pos.y + static_cast<double>( target.y - pos.y ) * i / steps ) ) };
                    isLit = point == target || point == pos || !isBlockingLight( getType( point ) );
                }

                if ( isLit ) {
                    mask.values[static_cast<size_t>( y ) * static_cast<size_t>( mask.size ) + static_cast<size_t>( x )] = 1;
                }
            }
        }

        return mask;
    }

    void View::Data::collectLights()
    {
        lights.clear();

        const int32_t firstX = std::max( left / tileSize - 5, 0 );
        const int32_t firstY = std::max( top / tileSize - 5, 0 );
        const int32_t lastX = std::min( ( left + scene.width ) / tileSize + 5, width - 1 );
        const int32_t lastY = std::min( ( top + scene.height ) / tileSize + 5, height - 1 );

        const auto addSource = [this]( const float x, const float y, const float radius, const Rgb & color, const Pos & pos ) {
            const int32_t maskRadius = std::min( static_cast<int32_t>( radius ) / tileSize + 1, 7 );
            lights.push_back( { x, y, radius, color, &getMask( pos, maskRadius ), false } );
        };

        for ( int32_t y = firstY; y <= lastY; ++y ) {
            for ( int32_t x = firstX; x <= lastX; ++x ) {
                const Pos pos{ x, y };
                const Cell & cell = cells[getIndex( pos )];
                if ( !cell.isExplored ) {
                    continue;
                }

                // Every flame has its own rhythm.
                const float phase = static_cast<float>( getHash( x, y, 1 ) % 628 ) / 100.0F;
                const float wave
                    = 1.0F + 0.05F * std::sin( static_cast<float>( time ) * 0.013F + phase ) + 0.04F * std::sin( static_cast<float>( time ) * 0.031F + phase * 3 );
                const float centerX = getCenterX( pos );
                const float centerY = getCenterY( pos );

                if ( cell.torch == WallTorch::BURNING ) {
                    const bool isFront = !isWallType( getType( { x, y + 1 } ) );
                    addSource( centerX, centerY + ( isFront ? 22.0F : 0.0F ), 215.0F * wave, Rgb{ 1.05F, 0.66F, 0.32F } * wave, isFront ? Pos{ x, y + 1 } : pos );
                }
                if ( cell.fire > 0 ) {
                    addSource( centerX, centerY, 120.0F * wave, Rgb{ 0.95F, 0.46F, 0.16F } * wave, pos );
                }
                if ( cell.poison > 0 ) {
                    addSource( centerX, centerY, 76.0F, { 0.16F, 0.42F, 0.10F }, pos );
                }
                if ( cell.type == TileType::STAIRS ) {
                    const float pulse = 0.85F + 0.15F * std::sin( static_cast<float>( time ) * 0.003F );
                    addSource( centerX, centerY, 110, Rgb{ 0.42F, 0.62F, 0.80F } * pulse, pos );
                }
            }
        }

        for ( const Pickup & pickup : pickups ) {
            if ( !isVisible( pickup.pos ) ) {
                continue;
            }
            const float x = getCenterX( pickup.pos );
            const float y = getCenterY( pickup.pos );
            if ( pickup.type == PickupType::ARTIFACT && pickup.itemId > 0 ) {
                const Rarity rarity = getItem( pickup.itemId ).rarity;
                const Rgb color
                    = rarity == Rarity::LEGENDARY ? Rgb{ 1.0F, 0.72F, 0.24F } : ( rarity == Rarity::RARE ? Rgb{ 0.66F, 0.36F, 1.0F } : Rgb{ 0.44F, 0.62F, 0.80F } );
                addSource( x, y, 100, color * 0.9F, pickup.pos );
            }
            else if ( pickup.type == PickupType::CHEST ) {
                addSource( x, y, 70, { 0.40F, 0.32F, 0.12F }, pickup.pos );
            }
            else if ( pickup.type == PickupType::HEART ) {
                addSource( x, y, 60, { 0.50F, 0.10F, 0.12F }, pickup.pos );
            }
        }

        for ( const Visual & visual : visuals ) {
            const Pos pos{ static_cast<int32_t>( visual.x ) / tileSize, static_cast<int32_t>( visual.y ) / tileSize };
            if ( !isVisible( pos ) || visual.deathTime >= 0 ) {
                continue;
            }
            if ( visual.actor.has( Status::BURNING ) || visual.actor.monsterId == Monster::FIRE_ELEMENT || visual.actor.monsterId == Monster::PHOENIX ) {
                addSource( visual.x, visual.y, 105, { 0.90F, 0.44F, 0.16F }, pos );
            }
            else if ( visual.actor.has( Status::FROZEN ) ) {
                addSource( visual.x, visual.y, 70, { 0.16F, 0.40F, 0.52F }, pos );
            }
        }

        // Short effects are free of masks: they are so quick that nobody will notice.
        for ( const Flight & flight : flights ) {
            const float progress = static_cast<float>( std::min( flight.time / flight.duration, 1.0 ) );
            Rgb color;
            switch ( flight.kind ) {
            case Projectile::FIREBALL:
                color = { 1.2F, 0.62F, 0.22F };
                break;
            case Projectile::MAGIC:
                color = { 0.42F, 0.44F, 1.1F };
                break;
            case Projectile::ICE:
                color = { 0.3F, 0.8F, 1.0F };
                break;
            default:
                continue;
            }
            lights.push_back(
                { flight.fromX + ( flight.toX - flight.fromX ) * progress, flight.fromY + ( flight.toY - flight.fromY ) * progress + 12, 130, color, nullptr, false } );
        }

        for ( const Flash & flash : flashes ) {
            const float progress = static_cast<float>( flash.time / flash.duration );
            lights.push_back( { flash.x, flash.y, flash.radius, flash.color * ( ( 1 - progress ) * ( 1 - progress ) ), nullptr, false } );
        }

        for ( const Bomb & bomb : bombs ) {
            const float pulse = 0.6F + 0.4F * std::sin( static_cast<float>( time ) * ( bomb.turns <= 1 ? 0.03F : 0.014F ) );
            lights.push_back( { getCenterX( bomb.pos ), getCenterY( bomb.pos ), 85, Rgb{ 1.0F, 0.32F, 0.12F } * pulse, nullptr, false } );
        }
    }

    void View::Data::updateLight()
    {
        nodeColumns = scene.width / lightStep + 3;
        nodeRows = scene.height / lightStep + 3;
        const size_t nodeCount = static_cast<size_t>( nodeColumns ) * static_cast<size_t>( nodeRows );
        lightRed.resize( nodeCount );
        lightGreen.resize( nodeCount );
        lightBlue.resize( nodeCount );
        lightX.resize( nodeCount );
        lightY.resize( nodeCount );
        nodeVisibility.resize( nodeCount );
        nodeExploration.resize( nodeCount );

        const int32_t firstX = ( left >> lightShift ) * lightStep;
        const int32_t firstY = ( top >> lightShift ) * lightStep;

        const Mood & mood = getMood( theme );
        const Visual * hero = getVisual( heroId );
        const float heroX = hero != nullptr ? hero->x : static_cast<float>( cameraX );
        const float heroY = hero != nullptr ? hero->y : static_cast<float>( cameraY );
        const float radius = static_cast<float>( ( torchRadius + 0.9 ) * tileSize * ( 0.98 + ( flicker - 1.0 ) * 0.55 ) );
        const float power = static_cast<float>( torchPower * flicker );

        const auto getTileValue = [this]( const std::vector<float> & values, const int32_t x, const int32_t y ) {
            return x >= 0 && y >= 0 && x < width && y < height ? values[static_cast<size_t>( y ) * static_cast<size_t>( width ) + static_cast<size_t>( x )] : 0.0F;
        };

        size_t index = 0;
        for ( int32_t j = 0; j < nodeRows; ++j ) {
            const int32_t y = firstY + j * lightStep;
            const int32_t shiftedY = y - tileSize / 2;
            const int32_t tileY = shiftedY >= 0 ? shiftedY / tileSize : ( shiftedY + 1 ) / tileSize - 1;
            const float partY = static_cast<float>( shiftedY - tileY * tileSize ) / static_cast<float>( tileSize );

            for ( int32_t i = 0; i < nodeColumns; ++i, ++index ) {
                const int32_t x = firstX + i * lightStep;
                const int32_t shiftedX = x - tileSize / 2;
                const int32_t tileX = shiftedX >= 0 ? shiftedX / tileSize : ( shiftedX + 1 ) / tileSize - 1;
                const float partX = static_cast<float>( shiftedX - tileX * tileSize ) / static_cast<float>( tileSize );

                const float w0 = ( 1 - partX ) * ( 1 - partY );
                const float w1 = partX * ( 1 - partY );
                const float w2 = ( 1 - partX ) * partY;
                const float w3 = partX * partY;
                const float visible = getTileValue( visibility, tileX, tileY ) * w0 + getTileValue( visibility, tileX + 1, tileY ) * w1
                                      + getTileValue( visibility, tileX, tileY + 1 ) * w2 + getTileValue( visibility, tileX + 1, tileY + 1 ) * w3;
                const float explored = getTileValue( exploration, tileX, tileY ) * w0 + getTileValue( exploration, tileX + 1, tileY ) * w1
                                       + getTileValue( exploration, tileX, tileY + 1 ) * w2 + getTileValue( exploration, tileX + 1, tileY + 1 ) * w3;

                nodeVisibility[index] = visible;
                nodeExploration[index] = explored;

                Rgb light = mood.explored * ( explored * explored ) + ( mood.visible + mood.explored * -1.0F ) * ( visible * explored );
                // Even the darkness has a weak direction of light to keep the relief visible.
                float directionX = -0.10F;
                float directionY = -0.14F;

                const float dx = heroX - static_cast<float>( x );
                const float dy = heroY - static_cast<float>( y );
                const float distance = std::sqrt( dx * dx + dy * dy );
                const float relative = distance / radius;
                if ( relative < 1.0F && visible > 0.01F ) {
                    const float falloff = 1 - relative * relative;
                    const Rgb color = relative < 0.45F ? mix( mood.torchNear, mood.torchMiddle, relative / 0.45F )
                                                       : mix( mood.torchMiddle, mood.torchFar, ( relative - 0.45F ) / 0.55F );
                    const float value = falloff * visible * power;
                    light = light + color * value;
                    const float strength = value * 1.1F / std::max( distance, 34.0F );
                    directionX += dx * strength;
                    directionY += dy * strength;
                }

                lightRed[index] = light.r;
                lightGreen[index] = light.g;
                lightBlue[index] = light.b;
                lightX[index] = directionX;
                lightY[index] = directionY;
            }
        }

        for ( const LightSource & source : lights ) {
            const int32_t firstColumn = std::max( ( static_cast<int32_t>( source.x - source.radius ) - firstX ) / lightStep, 0 );
            const int32_t firstRow = std::max( ( static_cast<int32_t>( source.y - source.radius ) - firstY ) / lightStep, 0 );
            const int32_t lastColumn = std::min( ( static_cast<int32_t>( source.x + source.radius ) - firstX ) / lightStep + 1, nodeColumns - 1 );
            const int32_t lastRow = std::min( ( static_cast<int32_t>( source.y + source.radius ) - firstY ) / lightStep + 1, nodeRows - 1 );
            const float squaredRadius = source.radius * source.radius;

            for ( int32_t j = firstRow; j <= lastRow; ++j ) {
                const int32_t y = firstY + j * lightStep;
                const float dy = source.y - static_cast<float>( y );
                for ( int32_t i = firstColumn; i <= lastColumn; ++i ) {
                    const int32_t x = firstX + i * lightStep;
                    const float dx = source.x - static_cast<float>( x );
                    const float squared = dx * dx + dy * dy;
                    if ( squared >= squaredRadius ) {
                        continue;
                    }

                    const size_t node = static_cast<size_t>( j ) * static_cast<size_t>( nodeColumns ) + static_cast<size_t>( i );
                    // Places which are not visible now remember a weak light.
                    float value = nodeVisibility[node] + 0.22F * nodeExploration[node] * ( 1 - nodeVisibility[node] );
                    if ( value < 0.01F ) {
                        continue;
                    }

                    if ( source.mask != nullptr ) {
                        const LightMask & mask = *source.mask;
                        const float maskX = static_cast<float>( x - tileSize / 2 ) / static_cast<float>( tileSize ) - static_cast<float>( mask.left );
                        const float maskY = static_cast<float>( y - tileSize / 2 ) / static_cast<float>( tileSize ) - static_cast<float>( mask.top );
                        const int32_t column = static_cast<int32_t>( std::floor( maskX ) );
                        const int32_t row = static_cast<int32_t>( std::floor( maskY ) );
                        if ( column < 0 || row < 0 || column + 1 >= mask.size || row + 1 >= mask.size ) {
                            continue;
                        }
                        const float partX = maskX - static_cast<float>( column );
                        const float partY = maskY - static_cast<float>( row );
                        const float * values = mask.values.data() + static_cast<ptrdiff_t>( row ) * mask.size + column;
                        value *= ( values[0] * ( 1 - partX ) + values[1] * partX ) * ( 1 - partY )
                                 + ( values[mask.size] * ( 1 - partX ) + values[mask.size + 1] * partX ) * partY;
                    }

                    const float falloff = 1 - squared / squaredRadius;
                    value *= falloff * falloff;

                    lightRed[node] += source.color.r * value;
                    lightGreen[node] += source.color.g * value;
                    lightBlue[node] += source.color.b * value;

                    const float strength = value * 1.1F / std::max( std::sqrt( squared ), 26.0F );
                    lightX[node] += dx * strength;
                    lightY[node] += dy * strength;
                }
            }
        }

        // Pain makes the world red for a moment, and the light must stay in the range of the integer math below.
        const float greenPower = 1 - std::min( hurtPower, 1.0F ) * 0.4F;
        for ( size_t i = 0; i < nodeCount; ++i ) {
            lightRed[i] = std::min( lightRed[i], 2.4F );
            lightGreen[i] = std::min( lightGreen[i] * greenPower, 2.4F );
            lightBlue[i] = std::min( lightBlue[i] * greenPower, 2.4F );
            const float brightness = std::max( ( lightRed[i] + lightGreen[i] + lightBlue[i] ) * 0.4F, 0.55F );
            lightX[i] = std::clamp( lightX[i] / brightness, -1.0F, 1.0F );
            lightY[i] = std::clamp( lightY[i] / brightness, -1.0F, 1.0F );
        }
    }

    Rgb View::Data::getLight( const float x, const float y ) const
    {
        const float nodeX = ( x - static_cast<float>( ( left >> lightShift ) * lightStep ) ) / static_cast<float>( lightStep );
        const float nodeY = ( y - static_cast<float>( ( top >> lightShift ) * lightStep ) ) / static_cast<float>( lightStep );
        const int32_t column = std::clamp( static_cast<int32_t>( nodeX ), 0, nodeColumns - 2 );
        const int32_t row = std::clamp( static_cast<int32_t>( nodeY ), 0, nodeRows - 2 );
        const float partX = std::clamp( nodeX - static_cast<float>( column ), 0.0F, 1.0F );
        const float partY = std::clamp( nodeY - static_cast<float>( row ), 0.0F, 1.0F );
        const size_t index = static_cast<size_t>( row ) * static_cast<size_t>( nodeColumns ) + static_cast<size_t>( column );
        const size_t below = index + static_cast<size_t>( nodeColumns );

        const auto get = [index, below, partX, partY]( const std::vector<float> & values ) {
            return ( values[index] * ( 1 - partX ) + values[index + 1] * partX ) * ( 1 - partY ) + ( values[below] * ( 1 - partX ) + values[below + 1] * partX ) * partY;
        };

        return { get( lightRed ), get( lightGreen ), get( lightBlue ) };
    }

    void View::Data::applyLight()
    {
        // Everything here is made of simple loops with 16-bit numbers: compilers turn them into vector instructions.
        constexpr size_t maxWidth{ 4096 };
        static std::array<std::array<uint16_t, maxWidth + 32>, 3> rowLight;
        static std::array<std::array<int16_t, maxWidth + 32>, 2> rowDirection;
        static std::array<uint16_t, maxWidth + 32> relief;

        const int32_t rowWidth = std::min( scene.width, static_cast<int32_t>( maxWidth ) );
        const int32_t shiftX = left & ( lightStep - 1 );
        const std::array<const std::vector<float> *, 3> colors{ &lightRed, &lightGreen, &lightBlue };
        const std::array<const std::vector<float> *, 2> directions{ &lightX, &lightY };

        for ( int32_t y = 0; y < scene.height; ++y ) {
            const int32_t row = ( ( top + y ) >> lightShift ) - ( top >> lightShift );
            const float part = static_cast<float>( ( top + y ) & ( lightStep - 1 ) ) / static_cast<float>( lightStep );
            const size_t first = static_cast<size_t>( row ) * static_cast<size_t>( nodeColumns );
            const size_t second = first + static_cast<size_t>( nodeColumns );

            for ( size_t channel = 0; channel < 3; ++channel ) {
                const float * upper = colors[channel]->data() + first;
                const float * lower = colors[channel]->data() + second;
                uint16_t * out = rowLight[channel].data();
                // 1.0 is 1024.
                int32_t from = static_cast<int32_t>( ( upper[0] * ( 1 - part ) + lower[0] * part ) * 1024 );
                for ( int32_t i = 0; i + 1 < nodeColumns; ++i, out += lightStep ) {
                    const int32_t to = static_cast<int32_t>( ( upper[i + 1] * ( 1 - part ) + lower[i + 1] * part ) * 1024 );
                    const int32_t step = to - from;
                    for ( int32_t k = 0; k < lightStep; ++k ) {
                        out[k] = static_cast<uint16_t>( from + step * k / lightStep );
                    }
                    from = to;
                }
            }

            for ( size_t channel = 0; channel < 2; ++channel ) {
                const float * upper = directions[channel]->data() + first;
                const float * lower = directions[channel]->data() + second;
                int16_t * out = rowDirection[channel].data();
                int32_t from = static_cast<int32_t>( ( upper[0] * ( 1 - part ) + lower[0] * part ) * 84 );
                for ( int32_t i = 0; i + 1 < nodeColumns; ++i, out += lightStep ) {
                    const int32_t to = static_cast<int32_t>( ( upper[i + 1] * ( 1 - part ) + lower[i + 1] * part ) * 84 );
                    const int32_t step = to - from;
                    for ( int32_t k = 0; k < lightStep; ++k ) {
                        out[k] = static_cast<int16_t>( from + step * k / lightStep );
                    }
                    from = to;
                }
            }

            Color * pixels = scene.getRow( y );
            const uint16_t * red = rowLight[0].data() + shiftX;
            const uint16_t * green = rowLight[1].data() + shiftX;
            const uint16_t * blue = rowLight[2].data() + shiftX;
            const int16_t * directionX = rowDirection[0].data() + shiftX;
            const int16_t * directionY = rowDirection[1].data() + shiftX;
            uint16_t * slope = relief.data();

            for ( int32_t x = 0; x < rowWidth; ++x ) {
                const int16_t normalX = static_cast<int16_t>( static_cast<int32_t>( pixels[x] >> 28U ) - 8 );
                const int16_t normalY = static_cast<int16_t>( static_cast<int32_t>( ( pixels[x] >> 24U ) & 15U ) - 8 );
                const int32_t value = 1024 + normalX * directionX[x] + normalY * directionY[x];
                // The slope looks to the light when it goes down in the direction of the light.
                slope[x] = static_cast<uint16_t>( value < 200 ? 200 : value );
            }

            for ( int32_t x = 0; x < rowWidth; ++x ) {
                const uint32_t pixel = pixels[x];
                const uint32_t light = slope[x];
                const uint32_t r = ( ( pixel >> 16U ) & 255U ) * ( ( red[x] * light ) >> 10U ) >> 10U;
                const uint32_t g = ( ( pixel >> 8U ) & 255U ) * ( ( green[x] * light ) >> 10U ) >> 10U;
                const uint32_t b = ( pixel & 255U ) * ( ( blue[x] * light ) >> 10U ) >> 10U;
                pixels[x] = flatSurface | ( ( r > 255U ? 255U : r ) << 16U ) | ( ( g > 255U ? 255U : g ) << 8U ) | ( b > 255U ? 255U : b );
            }
        }
    }

    // ---------------------------------------------------------------- Drawing

    void View::Data::drawTiles()
    {
        std::fill( scene.pixels.begin(), scene.pixels.end(), flatSurface );

        const auto getTile = []( const int32_t value ) { return value >= 0 ? value / tileSize : ( value + 1 ) / tileSize - 1; };
        const int32_t firstX = std::max( getTile( left ), 0 );
        const int32_t firstY = std::max( getTile( top ), 0 );
        const int32_t lastX = std::min( getTile( left + scene.width - 1 ), width - 1 );
        const int32_t lastY = std::min( getTile( top + scene.height - 1 ), height - 1 );
        if ( firstX > lastX || firstY > lastY ) {
            return;
        }

        for ( int32_t y = firstY; y <= lastY; ++y ) {
            for ( int32_t x = firstX; x <= lastX; ++x ) {
                const size_t index = getIndex( { x, y } );
                if ( isGroundReady[index] == 0 && cells[index].isExplored ) {
                    bakeTile( { x, y } );
                }
            }
        }

        // Prepare several more tiles which will be visible soon.
        int32_t budget = 6;
        for ( int32_t y = std::max( firstY - 2, 0 ); y <= std::min( lastY + 2, height - 1 ) && budget > 0; ++y ) {
            for ( int32_t x = std::max( firstX - 2, 0 ); x <= std::min( lastX + 2, width - 1 ) && budget > 0; ++x ) {
                const size_t index = getIndex( { x, y } );
                if ( isGroundReady[index] == 0 && cells[index].type != TileType::NOTHING ) {
                    bakeTile( { x, y } );
                    --budget;
                }
            }
        }

        const int32_t startX = std::max( left, 0 );
        const int32_t endX = std::min( left + scene.width, ground.width );
        const int32_t startY = std::max( top, 0 );
        const int32_t endY = std::min( top + scene.height, ground.height );
        if ( startX < endX ) {
            for ( int32_t y = startY; y < endY; ++y ) {
                std::memcpy( scene.getRow( y - top ) + ( startX - left ), ground.getRow( y ) + startX, static_cast<size_t>( endX - startX ) * sizeof( Color ) );
            }
        }

        for ( int32_t y = firstY; y <= lastY; ++y ) {
            for ( int32_t x = firstX; x <= lastX; ++x ) {
                const size_t index = getIndex( { x, y } );
                const Cell & cell = cells[index];
                if ( !cell.isExplored ) {
                    continue;
                }

                switch ( cell.type ) {
                case TileType::WATER:
                    drawWater( x, y );
                    break;
                case TileType::CHASM:
                    drawChasm( x, y );
                    break;
                case TileType::SPIKES:
                    drawSpikes( x, y );
                    break;
                default:
                    break;
                }

                if ( cell.poison > 0 ) {
                    // A puddle with bubbles.
                    drawBox( x * tileSize - left + 3, y * tileSize - top + 5, tileSize - 6, tileSize - 12, makeColor( 90, 150, 40 ), 90 );
                }
                if ( cell.ice > 0 ) {
                    drawBox( x * tileSize - left + 1, y * tileSize - top + 1, tileSize - 2, tileSize - 2, makeColor( 170, 225, 240 ), 120 );
                }
            }
        }
    }

    void View::Data::drawWater( const int32_t tileX, const int32_t tileY )
    {
        const Ramp & ramp = getMood( theme ).water;
        const int32_t startX = tileX * tileSize;
        const int32_t startY = tileY * tileSize;
        const bool isBankAbove = getType( { tileX, tileY - 1 } ) != TileType::WATER;
        const bool isBankLeft = getType( { tileX - 1, tileY } ) != TileType::WATER;
        const bool isBankRight = getType( { tileX + 1, tileY } ) != TileType::WATER;
        const bool isBankBelow = getType( { tileX, tileY + 1 } ) != TileType::WATER;
        const int32_t bottom = isBankBelow && isWallType( getType( { tileX, tileY + 1 } ) ) ? tileSize - wallLift : tileSize;

        const float moment = static_cast<float>( time ) * 0.001F;

        // Two waves which move in different directions. The values are the same for all tiles so they can be prepared for rows and columns.
        std::array<float, tileSize> wavesX{};
        std::array<float, tileSize> wavesX2{};
        for ( int32_t x = 0; x < tileSize; ++x ) {
            const float px = static_cast<float>( startX + x );
            wavesX[static_cast<size_t>( x )] = std::sin( px * 0.13F + moment * 1.7F ) + 0.5F * std::sin( px * 0.31F - moment * 2.3F );
            wavesX2[static_cast<size_t>( x )] = px * 0.17F + moment * 0.9F;
        }

        for ( int32_t y = 0; y < bottom; ++y ) {
            const int32_t sceneY = startY + y - top;
            if ( sceneY < 0 || sceneY >= scene.height ) {
                continue;
            }
            const float py = static_cast<float>( startY + y );
            const float waveY = std::sin( py * 0.29F + moment * 1.3F );
            const float phaseY = py * 0.41F - moment * 1.1F;

            Color * row = scene.getRow( sceneY );
            for ( int32_t x = std::max( 0, left - startX ); x < std::min( tileSize, left + scene.width - startX ); ++x ) {
                int32_t distance = 100;
                if ( isBankAbove ) {
                    distance = std::min( distance, y );
                }
                if ( isBankLeft ) {
                    distance = std::min( distance, x );
                }
                if ( isBankRight ) {
                    distance = std::min( distance, tileSize - 1 - x );
                }
                if ( isBankBelow ) {
                    distance = std::min( distance, bottom - 1 - y );
                }
                const int32_t uneven = static_cast<int32_t>( getHash( ( startX + x ) / 3, ( startY + y ) / 3, 12 ) % 3 );
                if ( distance < 2 + uneven ) {
                    // The stone bank.
                    Color & pixel = row[startX + x - left];
                    pixel = darken( pixel, distance < 1 + uneven ? 200 : 90 );
                    continue;
                }

                const size_t column = static_cast<size_t>( x );
                const float cross = wavesX2[column] + phaseY;
                // A triangle wave is much faster than a sine here.
                const float triangle = std::fabs( cross * 0.3183F - 2.0F * std::floor( cross * 0.1592F ) - 1.0F ) * 2 - 1;
                const float value = wavesX[column] * waveY * 0.5F + triangle * 0.5F;

                float brightness = 0.32F + value * 0.16F;
                if ( value > 0.74F ) {
                    brightness += ( value - 0.74F ) * 1.8F;
                }
                if ( isBankAbove && y < 12 ) {
                    brightness *= 0.5F + static_cast<float>( y ) * 0.04F;
                }
                if ( distance < 5 + uneven ) {
                    // Foam at the bank.
                    brightness += 0.16F + 0.08F * triangle;
                }

                const Rgb rgb = ramp.get( brightness );
                // The surface leans together with the waves, so the light of the torch glitters.
                const uint32_t normalX = static_cast<uint32_t>( 8 + static_cast<int32_t>( wavesX[column] * 3 ) );
                const uint32_t normalY = static_cast<uint32_t>( 8 + static_cast<int32_t>( triangle * 5 ) );
                row[startX + x - left] = ( toColor( rgb ) & 0xFFFFFFU ) | ( normalX << 28U ) | ( normalY << 24U );
            }
        }
    }

    void View::Data::drawChasm( const int32_t tileX, const int32_t tileY )
    {
        const int32_t startX = tileX * tileSize;
        const int32_t startY = tileY * tileSize;

        // How many tiles of the chasm are above: the wall of the chasm is visible there.
        int32_t above = 0;
        while ( above < 3 && getType( { tileX, tileY - above - 1 } ) == TileType::CHASM ) {
            ++above;
        }
        const bool isBankLeft = getType( { tileX - 1, tileY } ) != TileType::CHASM;
        const bool isBankRight = getType( { tileX + 1, tileY } ) != TileType::CHASM;
        const bool isBankBelow = getType( { tileX, tileY + 1 } ) != TileType::CHASM;
        const int32_t bottom = isBankBelow && isWallType( getType( { tileX, tileY + 1 } ) ) ? tileSize - wallLift : tileSize;

        const Mood & mood = getMood( theme );
        const Color deepColor = toColor( mood.water.dark );
        // The bottom moves slower than the edge.
        const int32_t deepX = left / 3 + 4096;
        const int32_t deepY = top / 3 + 4096;

        for ( int32_t y = 0; y < bottom; ++y ) {
            const int32_t sceneY = startY + y - top;
            if ( sceneY < 0 || sceneY >= scene.height ) {
                continue;
            }

            Color * row = scene.getRow( sceneY );
            const int32_t depth = above * tileSize + y;
            for ( int32_t x = std::max( 0, left - startX ); x < std::min( tileSize, left + scene.width - startX ); ++x ) {
                const int32_t globalX = startX + x;
                const int32_t uneven = static_cast<int32_t>( getHash( globalX / 4, tileY - above, 13 ) % 5 );
                Color & pixel = row[globalX - left];

                if ( above == 0 && y < 3 + uneven / 2 ) {
                    pixel = darken( pixel, y == 0 ? 256 : 230 );
                    continue;
                }

                const Color deep = stones.top.get( ( globalX - left / 3 * 0 + deepX ) % patternSize, ( startY + y + deepY ) % patternSize );
                Color color = blend( deepColor, darken( deep, 130 ), 90 );

                const int32_t wallDepth = 62 + uneven * 3;
                if ( depth < wallDepth ) {
                    const Color stone = stones.face.get( ( globalX + 60 ) % patternSize, 2 + ( depth % ( wallFaceHeight - 4 ) ) );
                    const uint32_t fade = static_cast<uint32_t>( 256 * ( wallDepth - depth ) / wallDepth );
                    color = ( blend( color, darken( stone, 200 ), fade ) & 0xFFFFFFU ) | ( stone & 0xFF000000U );
                }

                const int32_t side = std::min( isBankLeft ? x : 100, isBankRight ? tileSize - 1 - x : 100 );
                if ( side < 2 + uneven / 2 ) {
                    color = darken( stones.floor.get( globalX % patternSize, ( startY + y ) % patternSize ), side == 0 ? 220 : 120 );
                }
                else if ( side < 12 ) {
                    color = darken( color, static_cast<uint32_t>( 90 + side * 13 ) );
                }
                if ( isBankBelow && bottom - 1 - y < 2 + uneven / 3 ) {
                    color = stones.floor.get( globalX % patternSize, ( startY + y ) % patternSize );
                }

                pixel = color;
            }
        }
    }

    void View::Data::drawSpikes( const int32_t tileX, const int32_t tileY )
    {
        const float power = spikes[getIndex( { tileX, tileY } )];
        const bool isPermanent = cells[getIndex( { tileX, tileY } )].variant == 0;

        for ( int32_t i = 0; i < 9; ++i ) {
            const int32_t x = tileX * tileSize + 10 + ( i % 3 ) * 14 - left;
            const int32_t y = tileY * tileSize + 11 + ( i / 3 ) * 14 - top;
            const int32_t length = 3 + static_cast<int32_t>( power * 14 );
            for ( int32_t dy = 0; dy < length; ++dy ) {
                const int32_t half = dy * 3 / std::max( length, 6 );
                for ( int32_t dx = -half; dx <= half; ++dx ) {
                    if ( !scene.isInside( x + dx, y - length + 1 + dy ) ) {
                        continue;
                    }
                    Color color = dx < 0 ? makeColor( 226, 230, 236 ) : ( dx == 0 ? makeColor( 178, 182, 192 ) : makeColor( 90, 92, 104 ) );
                    if ( power > 0.5F && dy < length / 3 && ( isPermanent || dy < 2 ) ) {
                        color = isPermanent ? makeColor( 190, 30, 24 ) : makeColor( 255, 255, 255 );
                    }
                    scene.at( x + dx, y - length + 1 + dy ) = color;
                }
            }
        }
    }

    void View::Data::drawBars( const Pos & pos )
    {
        const float power = bars[getIndex( pos )];
        if ( power < 0.03F ) {
            return;
        }

        const bool isHorizontalPassage = isWallType( getType( { pos.x, pos.y - 1 } ) ) && isWallType( getType( { pos.x, pos.y + 1 } ) );
        const Rgb light = getLight( getCenterX( pos ), getCenterY( pos ) + 8 );
        const auto getLit = [&light]( const Rgb & rgb ) { return toColor( { rgb.r * light.r, rgb.g * light.g, rgb.b * light.b } ); };

        // Bars grow out of the floor.
        const int32_t barHeight = static_cast<int32_t>( power * 46 );
        const int32_t count = 5;
        for ( int32_t i = 0; i < count; ++i ) {
            const int32_t centerX = pos.x * tileSize + ( isHorizontalPassage ? tileSize / 2 : 5 + i * 9 + 1 ) - left;
            const int32_t bottom = pos.y * tileSize + ( isHorizontalPassage ? 8 + i * 8 : 34 ) - top;
            for ( int32_t dy = 0; dy < barHeight; ++dy ) {
                const int32_t y = bottom - dy;
                const bool isTip = dy > barHeight - 7;
                const int32_t half = isTip ? ( barHeight - dy ) / 3 : 2;
                for ( int32_t dx = -half; dx <= half; ++dx ) {
                    if ( !scene.isInside( centerX + dx, y ) ) {
                        continue;
                    }
                    const Rgb rgb = dx == -half ? Rgb{ 150, 150, 164 } : ( dx < 1 ? Rgb{ 108, 106, 120 } : ( dx == half ? Rgb{ 26, 24, 32 } : Rgb{ 66, 64, 78 } ) );
                    scene.at( centerX + dx, y ) = getLit( rgb );
                }
            }
        }

        if ( !isHorizontalPassage ) {
            for ( const int32_t level : { 12, 34 } ) {
                if ( level + 5 > barHeight ) {
                    continue;
                }
                for ( int32_t dy = 0; dy < 4; ++dy ) {
                    for ( int32_t x = 2; x < tileSize - 2; ++x ) {
                        const int32_t sceneX = pos.x * tileSize + x - left;
                        const int32_t sceneY = pos.y * tileSize + 34 - level + dy - top;
                        if ( scene.isInside( sceneX, sceneY ) ) {
                            scene.at( sceneX, sceneY ) = getLit( dy == 0 ? Rgb{ 160, 158, 172 } : ( dy == 3 ? Rgb{ 24, 22, 30 } : Rgb{ 92, 90, 106 } ) );
                        }
                    }
                }
            }
        }
    }

    void View::Data::drawShadows()
    {
        const Visual * hero = getVisual( heroId );
        const float heroX = hero != nullptr ? hero->x : 0;
        const float heroY = hero != nullptr ? hero->y : 0;
        const float torch = static_cast<float>( ( torchRadius + 0.9 ) * tileSize );

        const auto addShadow = [this]( const float centerX, const float centerY, const float radiusX, const float radiusY, const float directionX, const float directionY,
                                       const float length, const float power ) {
            const float reach = length + radiusX + 2;
            const int32_t fromX = std::max( static_cast<int32_t>( centerX - reach ) - left, 0 );
            const int32_t toX = std::min( static_cast<int32_t>( centerX + reach ) - left, scene.width - 1 );
            const int32_t fromY = std::max( static_cast<int32_t>( centerY - reach ) - top, 0 );
            const int32_t toY = std::min( static_cast<int32_t>( centerY + reach ) - top, scene.height - 1 );

            for ( int32_t y = fromY; y <= toY; ++y ) {
                Color * row = scene.getRow( y );
                const float dy = static_cast<float>( y + top ) - centerY;
                for ( int32_t x = fromX; x <= toX; ++x ) {
                    const float dx = static_cast<float>( x + left ) - centerX;
                    // The nearest point of the axis.
                    const float along = std::clamp( dx * directionX + dy * directionY, 0.0F, length );
                    const float sideX = ( dx - directionX * along ) / radiusX;
                    const float sideY = ( dy - directionY * along ) / radiusY;
                    const float distance = sideX * sideX + sideY * sideY;
                    if ( distance < 1 ) {
                        const float fade = 1 - 0.75F * along / std::max( length, 1.0F );
                        const float value = std::min( ( 1 - distance ) * 1.8F, 1.0F ) * power * fade;
                        row[x] = darken( row[x], static_cast<uint32_t>( ( 1 - value ) * 256 ) );
                    }
                }
            }
        };

        for ( const Visual & visual : visuals ) {
            const Pos pos{ static_cast<int32_t>( visual.x ) / tileSize, static_cast<int32_t>( visual.y ) / tileSize };
            if ( !isVisible( pos ) || ( visual.deathTime >= 0 && visual.deathTime > 250 ) ) {
                continue;
            }

            const CreatureImages & images = getCreatureImages( visual.actor.monsterId );
            const float size = std::clamp( static_cast<float>( images.width ) * 0.36F, 11.0F, 40.0F );
            const float dx = visual.x - heroX;
            const float dy = visual.y - heroY;
            const float distance = std::hypot( dx, dy );
            const float footY = visual.y + 13;

            if ( visual.actor.id == heroId || distance < 4 ) {
                addShadow( visual.x, footY, size, size * 0.42F, 0, 0, 0, 0.5F );
                continue;
            }

            // The farther from the flame, the longer the shadow is.
            const float power = std::clamp( 1.1F - distance / torch, 0.0F, 1.0F );
            const float length = visual.actor.isFlying ? 0.0F : std::min( 12 + distance * 0.16F, 44.0F ) * power;
            addShadow( visual.x, footY, size, size * ( visual.actor.isFlying ? 0.36F : 0.45F ), dx / distance, dy / distance, length,
                       visual.actor.isFlying ? 0.36F : 0.56F );
        }

        for ( const Pickup & pickup : pickups ) {
            if ( isVisible( pickup.pos ) ) {
                addShadow( getCenterX( pickup.pos ), getCenterY( pickup.pos ) + 12, 12, 5, 0, 0, 0, 0.5F );
            }
        }
    }

    void View::Data::drawMarks()
    {
        const float wave = 0.5F + 0.5F * std::sin( static_cast<float>( time ) * 0.0105F );

        const auto mark = [this]( const Pos & pos, const Color color, const Color border, const uint32_t inside, const uint32_t outside ) {
            if ( !isVisible( pos ) || isWallType( getType( pos ) ) ) {
                return;
            }

            const int32_t startX = pos.x * tileSize - left;
            const int32_t startY = pos.y * tileSize - top;
            const int32_t bottom = isWallType( getType( { pos.x, pos.y + 1 } ) ) ? tileSize - wallLift : tileSize;

            for ( int32_t y = std::max( 1, -startY ); y < std::min( bottom - 1, scene.height - startY ); ++y ) {
                Color * row = scene.getRow( startY + y );
                for ( int32_t x = std::max( 1, -startX ); x < std::min( tileSize - 1, scene.width - startX ); ++x ) {
                    const int32_t distanceX = std::min( x - 1, tileSize - 2 - x );
                    const int32_t distanceY = std::min( y - 1, bottom - 2 - y );
                    const int32_t distance = std::min( distanceX, distanceY );
                    Color & pixel = row[startX + x];
                    if ( distance < 2 ) {
                        // Corners are solid, sides are thin.
                        const bool isCorner = std::max( distanceX, distanceY ) < 11;
                        if ( isCorner || distance == 0 ) {
                            pixel = blend( pixel, border, isCorner ? 256 : outside );
                        }
                    }
                    else {
                        const uint32_t edge = distance < 10 ? static_cast<uint32_t>( ( 10 - distance ) * 7 ) : 0;
                        // Thin stripes look like a warning sign.
                        const uint32_t stripe = ( x + y ) % 8 < 3 ? 26 : 0;
                        pixel = blend( pixel, color, std::min( inside + edge + stripe, 220U ) );
                    }
                }
            }
        };

        if ( isSynchronized ) {
            std::vector<Pos> marked;
            for ( const Visual & visual : visuals ) {
                const Intent & intent = visual.actor.intent;
                if ( visual.deathTime >= 0 || visual.actor.id == heroId || ( intent.type != IntentType::ATTACK && intent.type != IntentType::SPECIAL )
                     || !World::isHostile( visual.actor ) ) {
                    continue;
                }

                for ( const Pos & pos : intent.tiles ) {
                    if ( std::find( marked.begin(), marked.end(), pos ) != marked.end() ) {
                        continue;
                    }
                    marked.push_back( pos );

                    if ( intent.type == IntentType::ATTACK ) {
                        mark( pos, makeColor( 210, 24, 16 ), makeColor( 255, static_cast<int32_t>( 90 + wave * 110 ), 60 ), static_cast<uint32_t>( 46 + wave * 66 ),
                              static_cast<uint32_t>( 110 + wave * 90 ) );
                    }
                    else {
                        mark( pos, makeColor( 120, 50, 190 ), makeColor( 200, 140, 255 ), static_cast<uint32_t>( 30 + wave * 44 ),
                              static_cast<uint32_t>( 90 + wave * 80 ) );
                    }
                }
            }
        }

        for ( const Bomb & bomb : bombs ) {
            for ( int32_t dy = -bomb.radius; dy <= bomb.radius; ++dy ) {
                for ( int32_t dx = -bomb.radius; dx <= bomb.radius; ++dx ) {
                    mark( { bomb.pos.x + dx, bomb.pos.y + dy }, makeColor( 230, 110, 20 ), makeColor( 255, 190, 80 ), static_cast<uint32_t>( 24 + wave * 40 ),
                          static_cast<uint32_t>( 60 + wave * 60 ) );
                }
            }
        }
    }

    void View::Data::drawBox( const int32_t x, const int32_t y, const int32_t boxWidth, const int32_t boxHeight, const Color color, const uint32_t alpha )
    {
        for ( int32_t py = std::max( y, 0 ); py < std::min( y + boxHeight, scene.height ); ++py ) {
            Color * row = scene.getRow( py );
            for ( int32_t px = std::max( x, 0 ); px < std::min( x + boxWidth, scene.width ); ++px ) {
                row[px] = blend( row[px], color, alpha );
            }
        }
    }

    void View::Data::drawFlame( const Flame & flame, const std::array<uint32_t, 64> & colors, const float x, const float y, const float size, const uint32_t power )
    {
        const int32_t outWidth = static_cast<int32_t>( static_cast<float>( Flame::width ) * size );
        const int32_t outHeight = static_cast<int32_t>( static_cast<float>( Flame::height ) * size );
        const int32_t startX = static_cast<int32_t>( std::lround( x ) ) - outWidth / 2 - left;
        const int32_t startY = static_cast<int32_t>( std::lround( y ) ) - outHeight - top;
        if ( outWidth <= 0 || outHeight <= 0 ) {
            return;
        }

        for ( int32_t j = std::max( -startY, 0 ); j < std::min( outHeight, scene.height - startY ); ++j ) {
            Color * row = scene.getRow( startY + j );
            const int32_t sourceY = j * Flame::height / outHeight;
            for ( int32_t i = std::max( -startX, 0 ); i < std::min( outWidth, scene.width - startX ); ++i ) {
                const float heat = flame.get( i * Flame::width / outWidth, sourceY );
                const uint32_t color = colors[static_cast<size_t>( std::clamp( static_cast<int32_t>( heat * 63 ), 0, 63 ) )];
                const uint32_t alpha = ( color >> 24U ) * power >> 8U;
                if ( alpha > 0 ) {
                    row[startX + i] = blend( row[startX + i], color, std::min( alpha + 1, 256U ) );
                }
            }
        }
    }

    void View::Data::drawGlow( const float x, const float y, const float radius, const Color color, const uint32_t power )
    {
        const int32_t size = static_cast<int32_t>( radius );
        const int32_t centerX = static_cast<int32_t>( std::lround( x ) ) - left;
        const int32_t centerY = static_cast<int32_t>( std::lround( y ) ) - top;
        const float squaredRadius = radius * radius;

        for ( int32_t dy = std::max( -size, -centerY ); dy <= std::min( size, scene.height - 1 - centerY ); ++dy ) {
            Color * row = scene.getRow( centerY + dy );
            for ( int32_t dx = std::max( -size, -centerX ); dx <= std::min( size, scene.width - 1 - centerX ); ++dx ) {
                const float value = 1 - static_cast<float>( dx * dx + dy * dy ) / squaredRadius;
                if ( value > 0 ) {
                    row[centerX + dx] = addLight( row[centerX + dx], color, static_cast<uint32_t>( value * value * static_cast<float>( power ) ) );
                }
            }
        }
    }

    void View::Data::drawFloorObjects()
    {
        const int32_t firstRow = std::max( top / tileSize - 1, 0 );
        const int32_t lastRow = std::min( ( top + scene.height ) / tileSize + 2, height - 1 );
        const int32_t firstColumn = std::max( left / tileSize - 1, 0 );
        const int32_t lastColumn = std::min( ( left + scene.width ) / tileSize + 1, width - 1 );

        for ( int32_t y = firstRow; y <= lastRow; ++y ) {
            for ( int32_t x = firstColumn; x <= lastColumn; ++x ) {
                const Pos pos{ x, y };
                const Cell & cell = cells[getIndex( pos )];
                if ( !cell.isExplored ) {
                    continue;
                }

                if ( cell.type == TileType::CLOSED_BARS || cell.type == TileType::DOORWAY ) {
                    drawBars( pos );
                }

                const float power = 0.35F + 0.65F * visibility[getIndex( pos )];
                const uint32_t hash = getHash( x, y, 8 );

                if ( cell.fire > 0 ) {
                    const float size = cell.fire == 1 ? 0.6F : 0.86F;
                    drawGlow( getCenterX( pos ), getCenterY( pos ), 52, makeColor( 255, 120, 30 ), static_cast<uint32_t>( 80 * power ) );
                    drawFlame( torchFlames[hash % 3], fireColors, getCenterX( pos ) - 9, getCenterY( pos ) + 13, size * 0.8F, static_cast<uint32_t>( 256 * power ) );
                    drawFlame( torchFlames[( hash + 1 ) % 3], fireColors, getCenterX( pos ) + 9, getCenterY( pos ) + 17, size, static_cast<uint32_t>( 256 * power ) );
                }

                if ( cell.torch == WallTorch::NONE ) {
                    continue;
                }

                const bool isFront = !isWallType( getType( { x, y + 1 } ) );
                const bool isAtLeft = !isFront && !isWallType( getType( { x - 1, y } ) );
                const float torchX = isFront ? getCenterX( pos ) : ( isAtLeft ? getCenterX( pos ) - 20 : getCenterX( pos ) + 20 );
                const float torchY = getCenterY( pos ) + ( isFront ? 2.0F : -6.0F );

                // The holder.
                const Rgb light = getLight( torchX, torchY + 20 );
                for ( int32_t dy = 0; dy < 13; ++dy ) {
                    const int32_t half = dy < 3 ? 4 : ( dy < 5 ? 3 : 1 );
                    for ( int32_t dx = -half; dx <= half; ++dx ) {
                        const int32_t sceneX = static_cast<int32_t>( torchX ) + dx - left;
                        const int32_t sceneY = static_cast<int32_t>( torchY ) + dy - top;
                        if ( scene.isInside( sceneX, sceneY ) ) {
                            const Rgb rgb = dy < 3 ? ( dx < 0 ? Rgb{ 150, 146, 150 } : Rgb{ 84, 80, 90 } ) : ( dx < 0 ? Rgb{ 140, 92, 50 } : Rgb{ 82, 48, 24 } );
                            scene.at( sceneX, sceneY )
                                = std::abs( dx ) == half && dy != 0 ? makeColor( 16, 10, 10 ) : toColor( { rgb.r * light.r, rgb.g * light.g, rgb.b * light.b } );
                        }
                    }
                }

                if ( cell.torch == WallTorch::BURNING ) {
                    drawGlow( torchX, torchY - 8, 58, makeColor( 255, 140, 50 ), static_cast<uint32_t>( 120 * power ) );
                    drawFlame( torchFlames[hash % 3], fireColors, torchX, torchY + 1, 0.62F, static_cast<uint32_t>( 256 * power ) );
                }
            }
        }

        for ( const Pickup & pickup : pickups ) {
            if ( !isVisible( pickup.pos ) ) {
                continue;
            }

            const float x = getCenterX( pickup.pos );
            const float y = getCenterY( pickup.pos );

            switch ( pickup.type ) {
            case PickupType::HEART:
                drawGlow( x, y - 2, 26, makeColor( 255, 60, 70 ), 100 );
                break;
            case PickupType::OIL:
                drawGlow( x, y - 2, 26, makeColor( 255, 150, 40 ), 90 );
                break;
            case PickupType::KEY:
                drawGlow( x, y - 2, 28, makeColor( 255, 220, 90 ), 110 );
                break;
            case PickupType::CONSUMABLE:
                drawGlow( x, y - 2, 26, getConsumableColor( pickup.value ), 80 );
                break;
            case PickupType::ARTIFACT: {
                if ( pickup.itemId <= 0 ) {
                    break;
                }

                // The pedestal.
                for ( int32_t dy = 0; dy < 13; ++dy ) {
                    const int32_t half = dy < 4 ? 17 : ( dy < 10 ? 13 : 16 );
                    for ( int32_t dx = -half; dx <= half; ++dx ) {
                        const int32_t sceneX = static_cast<int32_t>( x ) + dx - left;
                        const int32_t sceneY = static_cast<int32_t>( y ) + 5 + dy - top;
                        if ( scene.isInside( sceneX, sceneY ) ) {
                            const Color stone = stones.face.get( ( static_cast<int32_t>( x ) + dx ) % patternSize, 12 + dy );
                            const Rgb light = getLight( x + static_cast<float>( dx ), y + 10 );
                            const float power
                                = dy == 0 ? 1.7F : ( dy == 4 || dy == 12 || std::abs( dx ) == half ? 0.45F : 1.1F - 0.02F * static_cast<float>( dx + half ) );
                            scene.at( sceneX, sceneY )
                                = toColor( { static_cast<float>( getRed( stone ) ) * light.r * power, static_cast<float>( getGreen( stone ) ) * light.g * power,
                                             static_cast<float>( getBlue( stone ) ) * light.b * power } );
                        }
                    }
                }

                const float pulse = 1 + 0.12F * std::sin( static_cast<float>( time ) * 0.0038F );
                drawGlow( x, y - 12, 40 * pulse, getRarityColor( getItem( pickup.itemId ).rarity ), static_cast<uint32_t>( 130 * pulse ) );
                break;
            }
            default:
                break;
            }
        }
    }

    void View::Data::drawGlowingEffects()
    {
        for ( const Wave & wave : waves ) {
            const float progress = static_cast<float>( wave.time / wave.duration );
            const float radius = wave.radius * ( 1 - ( 1 - progress ) * ( 1 - progress ) );
            const float thickness = 5 + 9 * ( 1 - progress );
            const int32_t size = static_cast<int32_t>( radius + thickness );
            const int32_t centerX = static_cast<int32_t>( wave.x ) - left;
            const int32_t centerY = static_cast<int32_t>( wave.y ) - top;
            const float power = ( 1 - progress ) * 210;
            for ( int32_t dy = std::max( -size, -centerY ); dy <= std::min( size, scene.height - 1 - centerY ); ++dy ) {
                Color * row = scene.getRow( centerY + dy );
                for ( int32_t dx = std::max( -size, -centerX ); dx <= std::min( size, scene.width - 1 - centerX ); ++dx ) {
                    const float difference = std::fabs( std::sqrt( static_cast<float>( dx * dx + dy * dy ) ) - radius );
                    if ( difference < thickness ) {
                        row[centerX + dx] = addLight( row[centerX + dx], wave.color, static_cast<uint32_t>( ( 1 - difference / thickness ) * power ) );
                    }
                }
            }
        }

        for ( const Flight & flight : flights ) {
            const float progress = static_cast<float>( std::min( flight.time / flight.duration, 1.0 ) );
            const float x = flight.fromX + ( flight.toX - flight.fromX ) * progress;
            const float y = flight.fromY + ( flight.toY - flight.fromY ) * progress;

            switch ( flight.kind ) {
            case Projectile::FIREBALL:
                drawGlow( x, y, 42, makeColor( 255, 140, 40 ), 190 );
                break;
            case Projectile::MAGIC:
                drawGlow( x, y, 30, makeColor( 120, 110, 255 ), 220 );
                break;
            case Projectile::ICE:
                drawGlow( x, y, 30, makeColor( 90, 210, 240 ), 200 );
                break;
            default:
                break;
            }
        }

        for ( const Bolt & bolt : bolts ) {
            const float power = static_cast<float>( 1 - bolt.time / bolt.duration );
            for ( const fheroes2::Point & point : bolt.points ) {
                drawGlow( static_cast<float>( point.x ), static_cast<float>( point.y ), 44, bolt.color, static_cast<uint32_t>( 160 * power ) );
            }
        }

        if ( torchPower > 0.45 && world.state != RunState::DEAD ) {
            drawGlow( flameX, flameY - 46, 44, makeColor( 255, 150, 60 ), static_cast<uint32_t>( 110 * flicker ) );
        }
    }

    // ---------------------------------------------------------------- Conversion to the palette

    void View::Data::convertBackground()
    {
        background.resize( scene.pixels.size() );

        static std::vector<uint32_t> indexes;
        indexes.resize( static_cast<size_t>( scene.width ) );

        uint8_t * out = background.data();
        const uint8_t * nearest = palette.nearest.data();

        for ( int32_t y = 0; y < scene.height; ++y, out += scene.width ) {
            const Color * in = scene.getRow( y );
            // The pattern is attached to the floor: it does not move together with the camera.
            const std::array<uint32_t, 4> & patternRow = ditherPattern[static_cast<size_t>( ( top + y ) & 3 )];
            std::array<uint32_t, 4> addition{};
            for ( int32_t i = 0; i < 4; ++i ) {
                addition[static_cast<size_t>( i )] = patternRow[static_cast<size_t>( ( left + i ) & 3 )];
            }

            uint32_t * index = indexes.data();
            for ( int32_t x = 0; x < scene.width; ++x ) {
                const uint32_t pixel = in[x];
                const uint32_t value = addition[static_cast<size_t>( x & 3 )];
                const uint32_t r = ( ( pixel >> 16U ) & 255U ) + value;
                const uint32_t g = ( ( pixel >> 8U ) & 255U ) + value;
                const uint32_t b = ( pixel & 255U ) + value;
                // Subtracts the average of the pattern without going below zero or above 255.
                const uint32_t red = ( r < 4U ? 0U : ( r > 259U ? 255U : r - 4U ) ) >> 2U;
                const uint32_t green = ( g < 4U ? 0U : ( g > 259U ? 255U : g - 4U ) ) >> 2U;
                const uint32_t blue = ( b < 4U ? 0U : ( b > 259U ? 255U : b - 4U ) ) >> 2U;
                index[x] = ( red << 12U ) | ( green << 6U ) | blue;
            }

            for ( int32_t x = 0; x < scene.width; ++x ) {
                out[x] = nearest[index[x]];
            }
        }
    }

    uint8_t View::Data::getColorId( const Color color, const int32_t x, const int32_t y ) const
    {
        const uint32_t value = ditherPattern[static_cast<size_t>( y & 3 )][static_cast<size_t>( x & 3 )];
        const uint32_t r = std::clamp( ( ( color >> 16U ) & 255U ) + value, 4U, 259U ) - 4U;
        const uint32_t g = std::clamp( ( ( color >> 8U ) & 255U ) + value, 4U, 259U ) - 4U;
        const uint32_t b = std::clamp( ( color & 255U ) + value, 4U, 259U ) - 4U;
        return palette.nearest[( ( r >> 2U ) << 12U ) | ( ( g >> 2U ) << 6U ) | ( b >> 2U )];
    }

    // ---------------------------------------------------------------- Drawing on the screen

    void View::Data::copyBackground( const int32_t fromX, const int32_t fromY, const int32_t toX, const int32_t toY )
    {
        // The area is in pixels of the floor.
        const int32_t startX = std::max( fromX - left, 0 );
        const int32_t startY = std::max( fromY - top, 0 );
        const int32_t endX = std::min( toX - left, scene.width );
        const int32_t endY = std::min( toY - top, scene.height );
        if ( startX >= endX || startY >= endY ) {
            return;
        }

        static std::vector<uint8_t> line;
        const int32_t lineWidth = ( endX - startX ) * scale;
        line.resize( static_cast<size_t>( lineWidth ) );

        const int32_t screenX = ( left + startX ) * scale + originX;
        const int32_t skip = std::max( -screenX, 0 );
        const int32_t count = std::min( lineWidth, outputWidth - screenX ) - skip;
        if ( count <= 0 ) {
            return;
        }

        for ( int32_t y = startY; y < endY; ++y ) {
            const int32_t screenY = ( top + y ) * scale + originY;
            if ( screenY >= outputHeight || screenY + scale <= 0 ) {
                continue;
            }

            const uint8_t * in = background.data() + static_cast<ptrdiff_t>( y ) * scene.width + startX;
            const uint8_t * source = in;

            if ( scale == 2 ) {
                // The most usual case.
                uint8_t * out = line.data();
                for ( int32_t x = 0; x < endX - startX; ++x ) {
                    out[2 * x] = in[x];
                    out[2 * x + 1] = in[x];
                }
                source = line.data();
            }
            else if ( scale > 1 ) {
                uint8_t * out = line.data();
                for ( int32_t x = 0; x < endX - startX; ++x, out += scale ) {
                    std::memset( out, in[x], static_cast<size_t>( scale ) );
                }
                source = line.data();
            }

            for ( int32_t i = std::max( screenY, 0 ); i < std::min( screenY + scale, outputHeight ); ++i ) {
                std::memcpy( output + static_cast<ptrdiff_t>( i ) * outputWidth + screenX + skip, source + skip, static_cast<size_t>( count ) );
            }
        }
    }

    void View::Data::fillScreen( const int32_t fromX, const int32_t fromY, const int32_t toX, const int32_t toY, const uint8_t colorId )
    {
        const int32_t startX = std::max( fromX, 0 );
        const int32_t endX = std::min( toX, outputWidth );
        const int32_t endY = std::min( toY, outputHeight );
        for ( int32_t y = std::max( fromY, 0 ); y < endY; ++y ) {
            uint8_t * row = output + static_cast<ptrdiff_t>( y ) * outputWidth;
            for ( int32_t x = startX; x < endX; ++x ) {
                row[x] = colorId;
            }
        }
    }

    void View::Data::blendScreen( const int32_t fromX, const int32_t fromY, const int32_t toX, const int32_t toY, const Color color, const uint32_t alpha )
    {
        const int32_t startX = std::max( fromX, 0 );
        const int32_t endX = std::min( toX, outputWidth );
        const int32_t endY = std::min( toY, outputHeight );
        for ( int32_t y = std::max( fromY, 0 ); y < endY; ++y ) {
            uint8_t * row = output + static_cast<ptrdiff_t>( y ) * outputWidth;
            for ( int32_t x = startX; x < endX; ++x ) {
                row[x] = getColorId( blend( palette.colors[row[x]], color, alpha ), x / scale, y / scale );
            }
        }
    }

    void View::Data::drawBlock( const double x, const double y, const int32_t blockWidth, const int32_t blockHeight, const Color color, const uint32_t alpha )
    {
        const int32_t screenX = toScreenX( x );
        const int32_t screenY = toScreenY( y );
        if ( alpha >= 250 ) {
            fillScreen( screenX, screenY, screenX + blockWidth * scale, screenY + blockHeight * scale, getColorId( color, 1, 0 ) );
        }
        else if ( alpha > 0 ) {
            blendScreen( screenX, screenY, screenX + blockWidth * scale, screenY + blockHeight * scale, color, alpha );
        }
    }

    void View::Data::drawSprite( const fheroes2::Sprite & sprite, const double x, const double y, const SpriteStyle & style )
    {
        if ( sprite.empty() ) {
            return;
        }

        const int32_t spriteWidth = sprite.width();
        const int32_t spriteHeight = sprite.height();
        const int32_t startX = toScreenX( x );
        const int32_t startY = toScreenY( y );
        const float stepX = style.scaleX * static_cast<float>( scale );
        const float stepY = style.scaleY * static_cast<float>( scale );

        if ( startX > outputWidth + scale || startY > outputHeight + scale || startX + static_cast<int32_t>( stepX * static_cast<float>( spriteWidth + 1 ) ) < 0
             || startY + static_cast<int32_t>( stepY * static_cast<float>( spriteHeight + 1 ) ) < 0 ) {
            return;
        }

        // Every column of the art has its own light: the creature is lit by the light of the place where it stands.
        struct Column
        {
            int32_t source{ -1 };
            int32_t from{ 0 };
            int32_t to{ 0 };
            std::array<uint32_t, 3> light{};
        };

        static std::vector<Column> columns;
        columns.resize( static_cast<size_t>( spriteWidth ) + 2 );

        for ( int32_t i = 0; i < spriteWidth + 2; ++i ) {
            Column & column = columns[static_cast<size_t>( i )];
            column.from = startX + static_cast<int32_t>( std::floor( static_cast<float>( i - 1 ) * stepX + 0.5F ) );
            column.to = startX + static_cast<int32_t>( std::floor( static_cast<float>( i ) * stepX + 0.5F ) );
            column.source = i == 0 || i == spriteWidth + 1 ? -1 : ( style.isFlipped ? spriteWidth - i : i - 1 );

            Rgb light{ 1, 1, 1 };
            if ( style.lightY >= 0 ) {
                light = getLight( static_cast<float>( x ) + static_cast<float>( i - 1 ) * style.scaleX, style.lightY );
                const float brightness = light.r * 0.4F + light.g * 0.45F + light.b * 0.15F;
                if ( brightness < style.minLight ) {
                    const float addition = style.minLight - brightness;
                    light = light + Rgb{ addition, addition, addition * 1.15F };
                }
            }
            column.light = { static_cast<uint32_t>( light.r * 256 ), static_cast<uint32_t>( light.g * 256 ), static_cast<uint32_t>( light.b * 256 ) };
        }

        const uint8_t * image = sprite.image();
        const uint8_t * transform = sprite.singleLayer() ? nullptr : sprite.transform();

        const auto isSolid = [transform, spriteWidth, spriteHeight]( const int32_t column, const int32_t row ) {
            return column >= 0 && row >= 0 && row < spriteHeight && ( transform == nullptr || transform[row * spriteWidth + column] == 0 );
        };

        const uint8_t outlineId = getColorId( style.outline, 1, 0 );
        const bool isOutlineSolid = style.outlinePower >= 250;

        for ( int32_t row = -1; row <= spriteHeight; ++row ) {
            const int32_t fromY = startY + static_cast<int32_t>( std::floor( static_cast<float>( row ) * stepY + 0.5F ) );
            const int32_t toY = startY + static_cast<int32_t>( std::floor( static_cast<float>( row + 1 ) * stepY + 0.5F ) );
            if ( toY <= 0 || fromY >= outputHeight || fromY >= toY ) {
                continue;
            }

            for ( int32_t i = 0; i < spriteWidth + 2; ++i ) {
                const Column & column = columns[static_cast<size_t>( i )];
                if ( column.to <= 0 || column.from >= outputWidth ) {
                    continue;
                }

                if ( isSolid( column.source, row ) ) {
                    Color color = palette.colors[image[row * spriteWidth + column.source]];
                    if ( style.tintPower > 0 ) {
                        color = blend( color, style.tint, style.tintPower );
                    }

                    const uint32_t r = std::min( ( ( color >> 16U ) & 255U ) * column.light[0] >> 8U, 255U );
                    const uint32_t g = std::min( ( ( color >> 8U ) & 255U ) * column.light[1] >> 8U, 255U );
                    const uint32_t b = std::min( ( color & 255U ) * column.light[2] >> 8U, 255U );
                    color = flatSurface | ( r << 16U ) | ( g << 8U ) | b;

                    if ( style.flashPower > 0 ) {
                        color = blend( color, style.flash, style.flashPower );
                    }

                    if ( style.alpha >= 250 ) {
                        // The dithering belongs to the sprite, so it moves together with it.
                        fillScreen( column.from, fromY, column.to, toY, getColorId( color, column.source, row ) );
                    }
                    else {
                        blendScreen( column.from, fromY, column.to, toY, color, style.alpha );
                    }
                    continue;
                }

                if ( style.outlinePower > 0
                     && ( isSolid( column.source, row - 1 ) || isSolid( column.source, row + 1 )
                          || ( i > 0 && isSolid( columns[static_cast<size_t>( i - 1 )].source, row ) )
                          || ( i <= spriteWidth && isSolid( columns[static_cast<size_t>( i + 1 )].source, row ) ) ) ) {
                    if ( isOutlineSolid ) {
                        fillScreen( column.from, fromY, column.to, toY, outlineId );
                    }
                    else {
                        blendScreen( column.from, fromY, column.to, toY, style.outline, style.outlinePower );
                    }
                }
            }
        }
    }

    void View::Data::drawIcon( const Icon icon, const double x, const double y, const uint32_t alpha )
    {
        const IconImage & image = getIcon( icon );
        for ( size_t row = 0; row < image.rows.size(); ++row ) {
            const char * symbols = image.rows[row];
            for ( int32_t column = 0; symbols[column] != 0; ++column ) {
                if ( symbols[column] != '.' ) {
                    drawBlock( x + column, y + static_cast<double>( row ), 1, 1, getIconColor( symbols[column] ), alpha );
                }
            }
        }
    }

    void View::Data::drawScreenFlame( const Flame & flame, const double x, const double y, const float size )
    {
        const int32_t outWidth = static_cast<int32_t>( static_cast<float>( Flame::width ) * size );
        const int32_t outHeight = static_cast<int32_t>( static_cast<float>( Flame::height ) * size );

        for ( int32_t j = 0; j < outHeight; ++j ) {
            for ( int32_t i = 0; i < outWidth; ++i ) {
                const float heat = flame.get( i * Flame::width / outWidth, j * Flame::height / outHeight );
                const uint32_t color = fireColors[static_cast<size_t>( std::clamp( static_cast<int32_t>( heat * 63 ), 0, 63 ) )];
                const uint32_t alpha = color >> 24U;
                // Thin parts of the flame are transparent for every second pixel.
                if ( alpha > 40 + ditherPattern[static_cast<size_t>( j & 3 )][static_cast<size_t>( i & 3 )] * 12 ) {
                    drawBlock( x + i - outWidth / 2, y + j - outHeight, 1, 1, flatSurface | ( color & 0xFFFFFFU ) );
                }
            }
        }
    }

    void View::Data::drawScreenLine( const double fromX, const double fromY, const double toX, const double toY, const Color color, const uint32_t alpha )
    {
        const int32_t steps = static_cast<int32_t>( std::max( { std::fabs( toX - fromX ), std::fabs( toY - fromY ), 1.0 } ) );
        for ( int32_t i = 0; i <= steps; ++i ) {
            drawBlock( fromX + ( toX - fromX ) * i / steps, fromY + ( toY - fromY ) * i / steps, 1, 1, color, alpha );
        }
    }

    void View::Data::drawRemains()
    {
        for ( const Remains & remain : remains ) {
            const Pos pos{ static_cast<int32_t>( remain.x ) / tileSize, static_cast<int32_t>( remain.y ) / tileSize };
            if ( !isInside( pos ) || !cells[getIndex( pos )].isExplored ) {
                continue;
            }

            const CreatureImages & images = getCreatureImages( remain.monsterId );
            const fheroes2::Sprite & sprite = Assets::getImage( images.icnId, static_cast<uint32_t>( remain.frame ) );
            SpriteStyle style;
            style.isFlipped = remain.isLookingLeft;
            style.lightY = remain.y + 6;
            style.tint = makeColor( 40, 30, 34 );
            style.tintPower = static_cast<uint32_t>( std::min( remain.age / 1200, 1.0 ) * 110 );
            float offsetX = static_cast<float>( sprite.x() - images.centerX );
            if ( style.isFlipped ) {
                offsetX = -offsetX - static_cast<float>( sprite.width() );
            }
            drawSprite( sprite, static_cast<double>( remain.x + offsetX ), static_cast<double>( remain.y + 15 + static_cast<float>( sprite.y() ) ), style );
        }
    }

    void View::Data::drawCreature( const Visual & visual )
    {
        const CreatureImages & images = getCreatureImages( visual.actor.monsterId );
        const bool isDead = visual.deathTime >= 0;
        const bool isFrozen = visual.actor.has( Status::FROZEN );

        // Which part of the current tile is behind.
        const float walkedTiles = visual.walked / static_cast<float>( tileSize );
        const float tilePart = walkedTiles - std::floor( walkedTiles );

        // The number of the frame in the walking animation.
        int32_t moveIndex = -1;
        if ( !isDead && !isFrozen && visual.frames == nullptr && !images.move.empty() ) {
            const bool isMoving = !visual.path.empty() && visual.path.front().kind < ( images.isShapeshifter ? 0 : 2 );
            const bool isJumping = !visual.path.empty() && visual.path.front().kind == 1;
            const int32_t count = static_cast<int32_t>( images.move.size() );

            if ( images.isMoveInAir ) {
                // Wings do not depend on the distance. The creature does not land at once, otherwise it would be blinking between two short moves.
                if ( isMoving || isJumping || ( visual.restTime < 380 && !images.isShapeshifter ) ) {
                    moveIndex = static_cast<int32_t>( visual.age / 75 ) % count;
                }
            }
            else if ( isMoving ) {
                // One step is one tile, so the full cycle takes two tiles. It would be too fast to see anything otherwise.
                const size_t leg = static_cast<size_t>( std::floor( walkedTiles ) ) % 2;
                const int32_t from = images.movePoses[leg];
                const int32_t to = images.movePoses[1 - leg];
                const int32_t length = to > from ? to - from : to - from + count;
                moveIndex = ( from + static_cast<int32_t>( tilePart * static_cast<float>( length ) + 0.5F ) ) % count;
            }
        }
        const bool isWalking = moveIndex >= 0;

        int32_t frame = images.idle.front();
        if ( isDead ) {
            if ( visual.frames != nullptr && !visual.frames->empty() ) {
                const size_t index = static_cast<size_t>( visual.frameTime / visual.frameDuration );
                frame = ( *visual.frames )[std::min( index, visual.frames->size() - 1 )];
            }
        }
        else if ( isFrozen ) {
            frame = images.idle.front();
        }
        else if ( isWalking ) {
            frame = images.move[static_cast<size_t>( moveIndex )];
        }
        else if ( visual.frames != nullptr && !visual.frames->empty() ) {
            const size_t index = static_cast<size_t>( visual.frameTime / visual.frameDuration );
            frame = ( *visual.frames )[std::min( index, visual.frames->size() - 1 )];
        }
        else if ( images.idle.size() > 1 ) {
            frame = images.idle[static_cast<size_t>( visual.age / 140 ) % images.idle.size()];
        }

        const fheroes2::Sprite & sprite = Assets::getImage( images.icnId, static_cast<uint32_t>( frame ) );
        if ( sprite.empty() ) {
            return;
        }

        float x = visual.x;
        float y = visual.y;
        float jump = 0;
        SpriteStyle style;

        const float age = static_cast<float>( visual.age );

        if ( !isDead && !visual.path.empty() ) {
            const Waypoint & point = visual.path.front();
            if ( point.kind == 0 ) {
                // The walking animation has its own ups and downs.
                if ( !isWalking ) {
                    jump += ( 1 - std::cos( tilePart * 2 * static_cast<float>( pi ) ) ) * 1.2F;
                }
            }
            else {
                const float distance = std::hypot( point.x - visual.x, point.y - visual.y );
                const float progress = 1 - std::min( distance / std::max( point.length, 1.0F ), 1.0F );
                jump += std::sin( progress * static_cast<float>( pi ) ) * ( point.kind == 1 ? 16.0F : 5.0F );
            }
        }
        else if ( !isDead && !isFrozen ) {
            // Breathing.
            const float speed = visual.actor.isAwake || visual.actor.id == heroId ? 0.0058F : 0.0024F;
            // It starts smoothly after every stop.
            const float power = static_cast<float>( std::min( visual.restTime / 500, 1.0 ) );
            style.scaleY = 1.0F + power * 0.018F * std::sin( age * speed );
            style.scaleX = 1.0F - power * 0.010F * std::sin( age * speed );
        }

        if ( visual.actor.isFlying && !isDead ) {
            jump += 5.0F + 3.0F * std::sin( age * 0.0046F );
        }

        if ( visual.lungeTime >= 0 ) {
            const float progress = static_cast<float>( visual.lungeTime / 190 );
            // Quickly forward, slowly back.
            const float power = progress < 0.25F ? progress / 0.25F : 1 - ( progress - 0.25F ) / 0.75F;
            x += visual.lungeX * power;
            y += visual.lungeY * power;
        }
        if ( visual.recoilTime >= 0 ) {
            const float progress = static_cast<float>( visual.recoilTime / 170 );
            const float power = progress < 0.2F ? progress / 0.2F : 1 - ( progress - 0.2F ) / 0.8F;
            x += visual.recoilX * power;
            y += visual.recoilY * power;
        }

        // Trembling before an attack.
        if ( !isDead && isSynchronized && visual.actor.intent.type == IntentType::ATTACK && World::isHostile( visual.actor ) && visual.actor.id != heroId ) {
            x += std::sin( static_cast<float>( time ) * 0.045F ) * 0.8F;
        }

        style.isFlipped = visual.isLookingLeft;
        style.minLight = visual.actor.id == heroId ? 0.55F : 0.40F;
        style.lightY = visual.y + 9;

        if ( visual.spawnTime >= 0 ) {
            const float progress = static_cast<float>( visual.spawnTime / 320 );
            style.alpha = static_cast<uint32_t>( std::min( progress * 1.6F, 1.0F ) * 256 );
            style.flash = makeColor( 190, 130, 255 );
            style.flashPower = static_cast<uint32_t>( ( 1 - progress ) * 230 );
            style.scaleY *= 0.6F + 0.4F * std::min( progress * 1.5F, 1.0F );
        }
        if ( visual.flashTime > 0 ) {
            style.flash = visual.flashColor;
            style.flashPower = static_cast<uint32_t>( std::min( visual.flashTime / 110 * 1.6, 1.0 ) * 250 );
        }
        if ( visual.actor.isGhost && !isDead ) {
            style.alpha = std::min( style.alpha, static_cast<uint32_t>( 160 + 34 * std::sin( age * 0.003F ) ) );
        }

        if ( isFrozen ) {
            style.tint = makeColor( 150, 225, 250 );
            style.tintPower = 150;
            style.outline = makeColor( 210, 250, 255 );
            style.outlinePower = 256;
        }
        else if ( visual.actor.has( Status::POISON ) ) {
            style.tint = makeColor( 90, 180, 40 );
            style.tintPower = 60;
        }

        if ( !isDead && style.outlinePower == 0 && style.alpha >= 250 ) {
            const uint32_t pulse = static_cast<uint32_t>( 190 + 66 * std::sin( static_cast<float>( time ) * 0.006F ) );
            if ( visual.actor.isAlly || visual.actor.has( Status::CHARM ) ) {
                style.outline = darken( visual.actor.isAlly ? makeColor( 90, 230, 90 ) : makeColor( 255, 130, 180 ), pulse );
                style.outlinePower = 256;
            }
            else if ( visual.actor.has( Status::MARK ) ) {
                style.outline = darken( makeColor( 250, 40, 30 ), pulse );
                style.outlinePower = 256;
            }
            else if ( visual.actor.isElite ) {
                style.outline = darken( makeColor( 255, 200, 60 ), pulse );
                style.outlinePower = 256;
            }
            else if ( visual.actor.id != heroId ) {
                // A dark line separates creatures from the background.
                style.outline = makeColor( 8, 4, 8 );
                style.outlinePower = 130;
            }
        }

        float offsetX = static_cast<float>( isWalking ? images.moveOffsets[static_cast<size_t>( moveIndex )] : sprite.x() - images.centerX );
        if ( style.isFlipped ) {
            offsetX = -offsetX - static_cast<float>( sprite.width() );
        }

        if ( isWalking ) {
            y += static_cast<float>( images.airDrop );
        }

        const float baseY = y + 15 - jump;
        drawSprite( sprite, static_cast<double>( x + offsetX * style.scaleX ), static_cast<double>( baseY + static_cast<float>( sprite.y() ) * style.scaleY ), style );
    }

    void View::Data::drawPickup( const Pickup & pickup )
    {
        const double phase = static_cast<double>( getHash( pickup.pos.x, pickup.pos.y, 6 ) % 628 ) / 100.0;
        const double bob = std::sin( time * 0.0038 + phase ) * 2.6;
        const double x = static_cast<double>( getCenterX( pickup.pos ) );
        const double y = static_cast<double>( getCenterY( pickup.pos ) );

        SpriteStyle style;
        style.lightY = static_cast<float>( y ) + 6;
        style.minLight = 0.75F;
        style.outline = makeColor( 10, 6, 8 );
        style.outlinePower = 256;

        const auto drawCentered = [this, &style, x, y]( const fheroes2::Sprite & sprite, const float size, const double lift ) {
            style.scaleX = size;
            style.scaleY = size;
            const double realSize = static_cast<double>( size );
            drawSprite( sprite, x - sprite.width() * realSize / 2, y + 12 - sprite.height() * realSize - lift, style );
        };

        switch ( pickup.type ) {
        case PickupType::GOLD:
            drawCentered( Assets::getImage( ICN::OBJNRSRC, 13 ), 1.0F, 0 );
            break;
        case PickupType::HEART:
            drawIcon( Icon::HEART, x - 6, y - 8 - bob, 256 );
            break;
        case PickupType::OIL:
            drawIcon( Icon::OIL, x - 5, y - 6 - bob, 256 );
            break;
        case PickupType::KEY:
            drawIcon( Icon::KEY, x - 7, y - 5 - bob, 256 );
            break;
        case PickupType::CHEST:
            drawCentered( Assets::getImage( ICN::OBJNRSRC, 19 ), 1.0F, 0 );
            break;
        case PickupType::CONSUMABLE: {
            static const std::array<uint32_t, 3> indexes{ 1, 3, 4 };
            drawCentered( Assets::getImage( ICN::RESOURCE, indexes[static_cast<size_t>( std::clamp( pickup.value, 0, 2 ) )] ), 1.0F, 2 + bob );
            break;
        }
        case PickupType::ARTIFACT: {
            if ( pickup.itemId <= 0 ) {
                break;
            }

            const ItemInfo & item = getItem( pickup.itemId );
            // Pictures from the map have no background. The most powerful artifacts have only pictures with frames.
            const uint32_t mapImage = static_cast<uint32_t>( std::max( item.artifactId - 1, 0 ) * 2 + 1 );
            const bool isOnMap = item.artifactId > 4 && mapImage < 163 && Assets::getImage( ICN::OBJNARTI, mapImage ).width() > 4;
            style.minLight = 0.95F;
            style.outline = getRarityColor( item.rarity );
            drawCentered( isOnMap ? Assets::getImage( ICN::OBJNARTI, mapImage )
                                  : Assets::getImage( ICN::ARTFX, static_cast<uint32_t>( std::max( item.artifactId - 1, 0 ) ) ),
                          1.0F, 12 + bob );
            break;
        }
        default:
            break;
        }
    }

    void View::Data::drawObjects()
    {
        // Rows from top to bottom, walls hide everything that is behind them.
        const int32_t firstRow = std::max( top / tileSize - 1, 0 );
        const int32_t lastRow = std::min( ( top + scene.height ) / tileSize + 3, height - 1 );
        const int32_t firstColumn = std::max( left / tileSize - 1, 0 );
        const int32_t lastColumn = std::min( ( left + scene.width ) / tileSize + 1, width - 1 );

        std::vector<const Visual *> order;
        order.reserve( visuals.size() );
        for ( const Visual & visual : visuals ) {
            const Pos pos{ static_cast<int32_t>( visual.x ) / tileSize, static_cast<int32_t>( visual.y ) / tileSize };
            if ( visual.actor.id == heroId || isVisible( pos ) ) {
                order.push_back( &visual );
            }
        }
        std::stable_sort( order.begin(), order.end(), []( const Visual * first, const Visual * second ) { return first->y < second->y; } );

        size_t next = 0;

        for ( int32_t y = firstRow; y <= lastRow; ++y ) {
            // Walls of this row are in front of everybody from the previous rows. Neighbouring walls are copied together.
            if ( next > 0 ) {
                int32_t start = -1;
                for ( int32_t x = firstColumn; x <= lastColumn + 1; ++x ) {
                    const Pos pos{ x, y };
                    const bool isSolid = x <= lastColumn && cells[getIndex( pos )].isExplored && getType( pos ) != TileType::NOTHING && isWallType( getType( pos ) );
                    if ( isSolid && start < 0 ) {
                        start = x;
                    }
                    else if ( !isSolid && start >= 0 ) {
                        copyBackground( start * tileSize, y * tileSize - wallLift, x * tileSize, ( y + 1 ) * tileSize );
                        start = -1;
                    }
                }
            }

            for ( const Pickup & pickup : pickups ) {
                if ( pickup.pos.y == y && isVisible( pickup.pos ) ) {
                    drawPickup( pickup );
                }
            }

            for ( const Bomb & bomb : bombs ) {
                if ( bomb.pos.y == y && isVisible( bomb.pos ) ) {
                    drawIcon( Icon::BOMB, bomb.pos.x * tileSize + 17, bomb.pos.y * tileSize + 20 + std::sin( time * 0.02 ), 256 );
                }
            }

            const float limit = static_cast<float>( ( y + 1 ) * tileSize );
            while ( next < order.size() && ( order[next]->y < limit || y == lastRow ) ) {
                const Visual & visual = *order[next];
                drawCreature( visual );
                ++next;

                // Fire is in front of the creature which stands in it.
                const Pos pos{ static_cast<int32_t>( visual.x ) / tileSize, static_cast<int32_t>( visual.y ) / tileSize };
                if ( isInside( pos ) && cells[getIndex( pos )].fire > 0 ) {
                    drawScreenFlame( torchFlames[( getHash( pos.x, pos.y, 8 ) + 1 ) % 3], static_cast<double>( getCenterX( pos ) ) + 9,
                                     static_cast<double>( getCenterY( pos ) ) + 17, 0.7F );
                }
                else if ( visual.actor.has( Status::BURNING ) && visual.deathTime < 0 ) {
                    drawScreenFlame( torchFlames[0], static_cast<double>( visual.x ) - 7, static_cast<double>( visual.y ) + 17, 0.42F );
                    drawScreenFlame( torchFlames[2], static_cast<double>( visual.x ) + 8, static_cast<double>( visual.y ) + 18, 0.5F );
                }
            }
        }
    }

    void View::Data::drawSigns()
    {
        for ( const Visual & visual : visuals ) {
            const Pos pos{ static_cast<int32_t>( visual.x ) / tileSize, static_cast<int32_t>( visual.y ) / tileSize };
            if ( visual.deathTime >= 0 || visual.actor.id == heroId || !isVisible( pos ) ) {
                continue;
            }

            const CreatureImages & images = getCreatureImages( visual.actor.monsterId );
            const double x = static_cast<double>( visual.x );
            double y = static_cast<double>( visual.y ) + 15 - std::min( images.height, 150 ) - 7;
            y = std::max( y, viewY + 14 );

            // Health.
            if ( visual.hp < visual.maxHp || visual.actor.isBoss ) {
                const Color full = World::isHostile( visual.actor ) ? makeColor( 226, 44, 36 ) : makeColor( 90, 210, 80 );
                if ( visual.maxHp <= 8 ) {
                    const int32_t size = visual.maxHp <= 5 ? 5 : 4;
                    const int32_t totalWidth = visual.maxHp * size + 1;
                    const double start = x - totalWidth / 2;
                    drawBlock( start, y, totalWidth, 5, makeColor( 8, 4, 6 ) );
                    for ( int32_t i = 0; i < visual.maxHp; ++i ) {
                        const bool isFull = i < visual.hp;
                        const bool isLost = !isFull && static_cast<float>( i ) < visual.shownHp;
                        drawBlock( start + 1 + i * size, y + 1, size - 1, 3, isFull ? full : ( isLost ? makeColor( 255, 230, 170 ) : makeColor( 70, 40, 44 ) ) );
                        if ( isFull ) {
                            drawBlock( start + 1 + i * size, y + 1, size - 1, 1, makeColor( 255, 140, 120 ) );
                        }
                    }
                }
                else {
                    const int32_t barWidth = visual.actor.isBoss ? 74 : 38;
                    const int32_t inside = barWidth - 2;
                    const double start = x - barWidth / 2;
                    drawBlock( start, y, barWidth, 5, makeColor( 8, 4, 6 ) );
                    drawBlock( start + 1, y + 1, inside, 3, makeColor( 70, 40, 44 ) );
                    drawBlock( start + 1, y + 1,
                               static_cast<int32_t>( static_cast<float>( inside ) * std::max( visual.shownHp, 0.0F )
                                                     / static_cast<float>( std::max( visual.maxHp, 1 ) ) ),
                               3, makeColor( 255, 230, 170 ) );
                    drawBlock( start + 1, y + 1, inside * visual.hp / std::max( visual.maxHp, 1 ), 3, full );
                    drawBlock( start + 1, y + 1, inside * visual.hp / std::max( visual.maxHp, 1 ), 1, makeColor( 255, 140, 120 ) );
                }
                y -= 3;
            }

            // Active effects.
            std::vector<Icon> icons;
            static const std::array<std::pair<Status, Icon>, 7> statusIcons{ { { Status::STUN, Icon::STUN },
                                                                               { Status::FROZEN, Icon::FROZEN },
                                                                               { Status::BURNING, Icon::BURNING },
                                                                               { Status::POISON, Icon::POISON },
                                                                               { Status::FEAR, Icon::FEAR },
                                                                               { Status::CHARM, Icon::CHARM },
                                                                               { Status::MARK, Icon::MARK } } };
            for ( const std::pair<Status, Icon> & statusIcon : statusIcons ) {
                if ( visual.actor.has( statusIcon.first ) ) {
                    icons.push_back( statusIcon.second );
                }
            }
            if ( !icons.empty() ) {
                double iconX = x - static_cast<double>( icons.size() ) * 5;
                y -= 10;
                for ( const Icon icon : icons ) {
                    drawIcon( icon, iconX, y, 256 );
                    iconX += 10;
                }
            }

            if ( !isSynchronized || !World::isHostile( visual.actor ) ) {
                continue;
            }

            const double bounce = std::fabs( std::sin( time * 0.0075 ) ) * 3;
            if ( visual.actor.intent.type == IntentType::ATTACK ) {
                drawIcon( Icon::EXCLAMATION, x - 3, y - 13 - bounce, 256 );
            }
            else if ( visual.actor.intent.type == IntentType::SPECIAL ) {
                drawIcon( Icon::STAR, x - 4, y - 12 - bounce, 256 );
            }
            else if ( !visual.actor.isAwake ) {
                const double cycle = std::fmod( visual.age, 1600.0 ) / 1600.0;
                if ( cycle < 0.85 ) {
                    drawIcon( Icon::SLEEP, x + 6 + cycle * 7, y - cycle * 14, 256 );
                }
            }
        }
    }

    void View::Data::drawEffects()
    {
        // The flame of the hero.
        if ( torchPower > 0.45 && world.state != RunState::DEAD ) {
            const float size = static_cast<float>( 0.30 + 0.16 * std::clamp( world.torch / static_cast<double>( maxTorch ), 0.0, 1.0 ) );
            drawScreenFlame( torchFlames[1], static_cast<double>( flameX ), static_cast<double>( flameY ) - 36 - 2 * std::sin( time * 0.004 ), size );
        }

        for ( const Animation & animation : animations ) {
            if ( animation.time < 0 ) {
                continue;
            }
            const int32_t frame = animation.firstFrame + static_cast<int32_t>( animation.time / animation.frameDuration );
            const fheroes2::Sprite & sprite = Assets::getImage( animation.icnId, static_cast<uint32_t>( frame ) );
            if ( sprite.empty() ) {
                continue;
            }

            const double startX = static_cast<double>( animation.x ) + sprite.x();
            const double startY = static_cast<double>( animation.y ) + sprite.y();
            const uint8_t * image = sprite.image();
            const uint8_t * transform = sprite.transform();
            for ( int32_t j = 0; j < sprite.height(); ++j ) {
                for ( int32_t i = 0; i < sprite.width(); ++i ) {
                    if ( transform[j * sprite.width() + i] != 0 ) {
                        continue;
                    }

                    Color color = palette.colors[image[j * sprite.width() + i]];
                    if ( animation.tint != makeColor( 255, 255, 255 ) ) {
                        // Bright pixels of the sprite get the color of the effect.
                        const int32_t brightness = std::max( { getRed( color ), getGreen( color ), getBlue( color ) } );
                        const int32_t white = std::min( { getRed( color ), getGreen( color ), getBlue( color ) } );
                        color = addLight( darken( animation.tint, static_cast<uint32_t>( std::min( brightness * 5 / 4, 256 ) ) ), makeColor( 255, 255, 255 ),
                                          static_cast<uint32_t>( white ) );
                    }
                    const int32_t screenX = toScreenX( startX + i );
                    const int32_t screenY = toScreenY( startY + j );
                    fillScreen( screenX, screenY, screenX + scale, screenY + scale, getColorId( color, i, j ) );
                }
            }
        }

        for ( const Flight & flight : flights ) {
            const double progress = std::min( flight.time / flight.duration, 1.0 );
            const double dx = static_cast<double>( flight.toX - flight.fromX );
            const double dy = static_cast<double>( flight.toY - flight.fromY );
            const double x = static_cast<double>( flight.fromX ) + dx * progress;
            const double y = static_cast<double>( flight.fromY ) + dy * progress - std::sin( progress * pi ) * 6;
            const double length = std::max( std::hypot( dx, dy ), 1.0 );

            switch ( flight.kind ) {
            case Projectile::ARROW: {
                // Shaft, feathers and a bright trail.
                const auto drawPart = [this, x, y, dx, dy, length]( const double from, const double to, const double side, const Color color, const uint32_t alpha ) {
                    const double sideX = -dy / length * side;
                    const double sideY = dx / length * side;
                    drawScreenLine( x - dx / length * from + sideX, y - dy / length * from + sideY, x - dx / length * to + sideX, y - dy / length * to + sideY, color,
                                    alpha );
                };
                drawPart( 18, 50, 0, makeColor( 255, 240, 200 ), 80 );
                drawPart( 0, 18, 1, makeColor( 30, 16, 8 ), 256 );
                drawPart( 0, 18, 0, makeColor( 220, 180, 120 ), 256 );
                drawPart( 15, 20, -2, makeColor( 230, 230, 236 ), 256 );
                drawPart( 15, 20, 2, makeColor( 230, 230, 236 ), 256 );
                drawPart( -4, 1, 0, makeColor( 255, 255, 255 ), 256 );
                break;
            }
            case Projectile::FIREBALL:
                drawBall( x, y, 8, makeColor( 230, 70, 12 ), makeColor( 255, 190, 60 ) );
                break;
            case Projectile::MAGIC:
                drawBall( x, y, 6, makeColor( 90, 70, 220 ), makeColor( 190, 200, 255 ) );
                break;
            case Projectile::ICE:
                drawBall( x, y, 6, makeColor( 60, 150, 180 ), makeColor( 200, 245, 255 ) );
                break;
            case Projectile::BONE:
            case Projectile::ROCK: {
                const int32_t icnId = flight.kind == Projectile::ROCK ? ICN::BOULDER : ICN::HALFLMSL;
                const uint32_t count = std::max( Assets::getImageCount( icnId ), 1U );
                const fheroes2::Sprite & sprite = Assets::getImage( icnId, static_cast<uint32_t>( flight.time / 25 ) % count );
                drawSprite( sprite, x + sprite.x(), y + sprite.y(), {} );
                break;
            }
            default:
                break;
            }
        }

        for ( const Bolt & bolt : bolts ) {
            const double progress = bolt.time / bolt.duration;
            const uint32_t power = static_cast<uint32_t>( ( 1 - progress ) * 256 );
            // The shape changes several times.
            const int32_t shape = static_cast<int32_t>( bolt.time / 45 );

            for ( size_t i = 0; i + 1 < bolt.points.size(); ++i ) {
                const double fromX = bolt.points[i].x;
                const double fromY = bolt.points[i].y;
                const double dx = bolt.points[i + 1].x - fromX;
                const double dy = bolt.points[i + 1].y - fromY;
                const double length = std::max( std::hypot( dx, dy ), 1.0 );
                const int32_t count = std::max( static_cast<int32_t>( length / 9 ), 2 );

                for ( int32_t branch = 0; branch < 2; ++branch ) {
                    double previousX = fromX;
                    double previousY = fromY;
                    for ( int32_t k = 1; k <= count; ++k ) {
                        const double part = static_cast<double>( k ) / count;
                        const double noise = static_cast<double>( getNoise( k + branch * 50, static_cast<int32_t>( i ) * 13 + shape, bolt.points[i].x ) ) - 0.5;
                        const double shift = k == count ? 0.0 : noise * ( branch == 0 ? 20 : 34 );
                        const double x = fromX + dx * part - dy / length * shift;
                        const double y = fromY + dy * part + dx / length * shift;
                        if ( branch == 0 ) {
                            const bool isSteep = std::fabs( y - previousY ) > std::fabs( x - previousX );
                            const double sideX = isSteep ? 1 : 0;
                            const double sideY = isSteep ? 0 : 1;
                            drawScreenLine( previousX + sideX, previousY + sideY, x + sideX, y + sideY, bolt.color, power * 3 / 4 );
                            drawScreenLine( previousX - sideX, previousY - sideY, x - sideX, y - sideY, bolt.color, power * 3 / 4 );
                        }
                        drawScreenLine( previousX, previousY, x, y, branch == 0 ? makeColor( 255, 255, 255 ) : bolt.color, branch == 0 ? power : power / 2 );
                        previousX = x;
                        previousY = y;
                    }
                }
            }
        }

        for ( const Particle & particle : particles ) {
            const float progress = 1 - std::max( particle.life / particle.maxLife, 0.0F );
            const double x = static_cast<double>( particle.x );
            const double y = static_cast<double>( particle.y - particle.z );

            Color color = blend( particle.start, particle.end, static_cast<uint32_t>( progress * 256 ) );
            const int32_t size = progress > 0.6F ? std::max( particle.size - 1, 1 ) : particle.size;
            if ( particle.kind == ParticleKind::DUST ) {
                const Rgb light = getLight( particle.x, particle.y );
                color = toColor( { static_cast<float>( getRed( color ) ) * light.r, static_cast<float>( getGreen( color ) ) * light.g,
                                   static_cast<float>( getBlue( color ) ) * light.b } );
            }
            drawBlock( x, y, size, size, color, static_cast<uint32_t>( std::min( ( 1 - progress ) * 3.0F, 1.0F ) * 256 ) );
        }
    }

    void View::Data::drawBall( const double x, const double y, const int32_t radius, const Color outside, const Color inside )
    {
        for ( int32_t dy = -radius; dy <= radius; ++dy ) {
            for ( int32_t dx = -radius; dx <= radius; ++dx ) {
                const int32_t distance = dx * dx + dy * dy;
                if ( distance <= radius * radius ) {
                    const uint32_t value = static_cast<uint32_t>( 256 - distance * 256 / ( radius * radius ) );
                    const Color color = value > 176 ? makeColor( 255, 255, 240 ) : blend( outside, inside, std::min( value * 3 / 2, 256U ) );
                    drawBlock( x + dx, y + dy, 1, 1, color );
                }
            }
        }
    }

    void View::Data::drawLabels()
    {
        for ( const Label & label : labels ) {
            const double progress = label.time / label.duration;
            // Jumps out, stops and disappears.
            const double jump = progress < 0.35 ? 1 - ( 1 - progress / 0.35 ) * ( 1 - progress / 0.35 ) : 1.0;
            const int32_t labelWidth = label.image.width();
            const int32_t labelHeight = label.image.height();
            const int32_t startX = toScreenX( static_cast<double>( label.x ) - labelWidth / 2 );
            const int32_t startY = toScreenY( static_cast<double>( label.y ) - jump * 16 - progress * 6 - labelHeight / 2 );
            const uint8_t * image = label.image.image();
            const uint8_t * transform = label.image.transform();
            const uint32_t flash = progress < 0.12 ? 200 : 0;

            const auto isSolid = [transform, labelWidth, labelHeight]( const int32_t x, const int32_t y ) {
                return x >= 0 && y >= 0 && x < labelWidth && y < labelHeight && transform[y * labelWidth + x] == 0;
            };

            for ( int32_t y = 0; y < labelHeight; ++y ) {
                for ( int32_t x = 0; x < labelWidth; ++x ) {
                    // Disappears pixel by pixel.
                    if ( progress > 0.75 && static_cast<double>( getNoise( x, y, 4 ) ) < ( progress - 0.75 ) * 4 ) {
                        continue;
                    }

                    Color color = makeColor( 10, 6, 8 );
                    if ( isSolid( x, y ) ) {
                        const Color source = palette.colors[image[y * labelWidth + x]];
                        const uint32_t brightness
                            = static_cast<uint32_t>( std::min( std::max( { getRed( source ), getGreen( source ), getBlue( source ) } ) + 24, 256 ) );
                        color = blend( darken( label.color, brightness ), makeColor( 255, 255, 255 ), flash );
                    }
                    else if ( !isSolid( x - 1, y ) && !isSolid( x + 1, y ) && !isSolid( x, y - 1 ) && !isSolid( x, y + 1 ) && !isSolid( x - 1, y - 1 )
                              && !isSolid( x + 1, y + 1 ) ) {
                        continue;
                    }

                    fillScreen( startX + x * scale, startY + y * scale, startX + ( x + 1 ) * scale, startY + ( y + 1 ) * scale, getColorId( color, 1, 0 ) );
                }
            }
        }
    }

    void View::Data::drawPrices()
    {
        for ( const Pickup & pickup : pickups ) {
            if ( ( pickup.goldPrice <= 0 && pickup.healthPrice <= 0 ) || !isVisible( pickup.pos ) ) {
                continue;
            }

            const bool isGold = pickup.goldPrice > 0;
            const int32_t price = isGold ? world.getPrice( pickup ) : pickup.healthPrice;
            const bool isEnough = isGold ? world.gold >= price : world.hero.maxHp > price;

            const fheroes2::Text text( std::to_string( price ), isGold && isEnough ? fheroes2::FontType::smallYellow() : fheroes2::FontType::smallWhite() );
            fheroes2::Sprite image( text.width(), text.height() + 2 );
            image.reset();
            text.draw( 0, 1, image );

            const int32_t boxWidth = image.width() + 15;
            const double x = pickup.pos.x * tileSize + tileSize / 2 - boxWidth / 2;
            const double y = pickup.pos.y * tileSize + tileSize - 9;

            drawBlock( x, y, boxWidth, 13, isEnough ? makeColor( 30, 22, 18 ) : makeColor( 90, 16, 16 ) );
            drawBlock( x + 1, y - 1, boxWidth - 2, 1, isEnough ? makeColor( 150, 110, 50 ) : makeColor( 200, 60, 50 ) );
            drawBlock( x + 1, y + 13, boxWidth - 2, 1, makeColor( 10, 6, 6 ) );

            // A coin or a drop of blood.
            for ( int32_t dy = 0; dy < 7; ++dy ) {
                for ( int32_t dx = 0; dx < 7; ++dx ) {
                    const int32_t distance = ( dx - 3 ) * ( dx - 3 ) + ( dy - 3 ) * ( dy - 3 );
                    if ( distance <= 10 ) {
                        const Color color = isGold ? ( distance > 6 ? makeColor( 170, 110, 20 ) : makeColor( 250, 210, 80 ) )
                                                   : ( distance > 6 ? makeColor( 120, 10, 16 ) : makeColor( 230, 50, 50 ) );
                        drawBlock( x + 3 + dx, y + 3 + dy, 1, 1, color );
                    }
                }
            }

            drawSprite( image, x + 12, y + 1, {} );
        }
    }

    // ---------------------------------------------------------------- Interface

    View::View( World & world )
        : _data( std::make_unique<Data>( world ) )
    {
        _data->reset();
    }

    View::~View() = default;

    void View::onNewFloor()
    {
        _data->reset();
    }

    void View::addEvents( const std::vector<Event> & events )
    {
        Data & data = *_data;

        // Nothing can be lost.
        data.playEverything();

        if ( events.empty() ) {
            data.synchronize();
            return;
        }

        data.queue = events;
        data.queuePosition = 0;
        data.isSynchronized = false;

        // Long chains of events are played faster: the whole turn should not take more than 1/5 of a second.
        double duration = 0;
        int32_t previousStep = -1;
        for ( const Event & event : events ) {
            double eventTime = 0;
            switch ( event.type ) {
            case EventType::ATTACK:
                eventTime = 65;
                break;
            case EventType::PROJECTILE:
                eventTime = getRange( event.from, event.to ) > 1 ? 120 : 0;
                break;
            case EventType::EXPLOSION:
            case EventType::LIGHTNING:
                eventTime = 60;
                break;
            case EventType::MOVE:
                eventTime = 30;
                break;
            default:
                break;
            }

            if ( event.step != previousStep || eventTime > 60 ) {
                duration += eventTime;
                previousStep = event.step;
            }
        }
        data.timeScale = std::min( 1.0, 230.0 / std::max( duration, 1.0 ) );

        data.playStep();
    }

    bool View::isBusy() const
    {
        return !_data->isSynchronized;
    }

    void View::skip()
    {
        _data->playEverything();
    }

    void View::setNextStepTime( const double time )
    {
        _data->nextStepTime = time;
    }

    void View::draw( fheroes2::Image & output, const int32_t scale, const double deltaTime )
    {
        Data & data = *_data;

        if ( data.width != data.world.floor.width || data.height != data.world.floor.height || data.cells.size() != data.world.floor.cells.size() ) {
            data.reset();
        }

        data.output = output.image();
        data.outputWidth = output.width();
        data.outputHeight = output.height();
        data.scale = std::max( scale, 1 );

        const int32_t sceneWidth = data.outputWidth / data.scale + 2;
        const int32_t sceneHeight = data.outputHeight / data.scale + 2;
        if ( data.scene.width != sceneWidth || data.scene.height != sceneHeight ) {
            data.scene.resize( sceneWidth, sceneHeight );
        }

        // The death of a boss is shown slowly.
        double time = std::max( deltaTime, 0.0 );
        if ( data.slowTime > 0 ) {
            data.slowTime -= time;
            time *= 0.35;
        }

        data.time += time;
        data.updateQueue( time );
        data.updateVisuals( time );
        data.updateEffects( time );
        data.updateCamera( time );

        // The background: everything that belongs to the floor.
        data.drawTiles();
        data.drawShadows();
        data.collectLights();
        data.updateLight();
        data.applyLight();
        data.drawMarks();
        data.drawFloorObjects();
        data.drawGlowingEffects();
        data.convertBackground();
        data.copyBackground( data.left, data.top, data.left + sceneWidth, data.top + sceneHeight );

        // Everything that moves.
        data.drawRemains();
        data.drawObjects();
        data.drawEffects();
        data.drawSigns();
        data.drawPrices();
        data.drawLabels();
    }

    fheroes2::Point View::getTileCenter( const Pos & pos ) const
    {
        return { _data->toScreenX( pos.x * tileSize + tileSize / 2 ), _data->toScreenY( pos.y * tileSize + tileSize / 2 ) };
    }

    Pos View::getTileAt( const fheroes2::Point & point ) const
    {
        return { static_cast<int32_t>( std::floor( ( _data->viewX + static_cast<double>( point.x ) / _data->scale ) / tileSize ) ),
                 static_cast<int32_t>( std::floor( ( _data->viewY + static_cast<double>( point.y ) / _data->scale ) / tileSize ) ) };
    }
}
