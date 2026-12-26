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
#include <deque>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <utility>

#include "audio.h"
#include "battle_animation.h"
#include "dungeon_art.h"
#include "dungeon_effects.h"
#include "dungeon_enemies.h"
#include "dungeon_ground.h"
#include "dungeon_items.h"
#include "dungeon_map_rooms.h"
#include "dungeon_menu.h"
#include "dungeon_torch.h"
#include "game_assets.h"
#include "icn.h"
#include "image.h"
#include "image_palette.h"
#include "monster.h"
#include "monster_anim.h"
#include "monster_info.h"
#include "translations.h"
#include "ui_text.h"

// The whole picture is made in true colors. Creatures and things have big pixels, but the floor and walls are drawn in the real resolution of the screen: they are
// multiplied by the color of the light, and they have relief which reacts to the direction to the flame. Fog takes the light too.
//
// Order of drawing: stone (prepared in advance), water, stains -> light -> shadows and glow -> fog -> marks of attacks, spikes, flames -> things and creatures (each
// has its own light, their feet are in the fog) from top to bottom -> flames, projectiles and particles -> texts.
namespace Dungeon
{
    namespace
    {
        constexpr int32_t tileSize{ 48 };
        // Walls are seen from above and from the front: the dark top is moved up by 'wallLift' pixels, the front face takes the rest of the tile.
        constexpr int32_t wallLift{ 14 };

        // The light is calculated for every 8th pixel and is interpolated between them.
        constexpr int32_t lightShift{ 3 };
        constexpr int32_t lightStep{ 1 << lightShift };

        // The same for the fog.
        constexpr int32_t fogShift{ 2 };
        constexpr int32_t fogStep{ 1 << fogShift };
        // The fog is thinner above the floor: this is the height where only a half of it is left.
        constexpr float fogHeight{ 90 };

        constexpr double pi{ 3.14159265358979 };

        // ------------------------------------------------------------ Colors

        // Colors are 0xAARRGGBB. The highest byte is important only for layers of the floor, see cover().
        using Color = uint32_t;

        constexpr uint32_t opaque{ 0xFF000000U };

        constexpr Color makeColor( const int32_t red, const int32_t green, const int32_t blue )
        {
            return opaque | ( static_cast<uint32_t>( red ) << 16U ) | ( static_cast<uint32_t>( green ) << 8U ) | static_cast<uint32_t>( blue );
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

        Color toColor( const Rgb & rgb )
        {
            return makeColor( std::clamp( static_cast<int32_t>( rgb.r ), 0, 255 ), std::clamp( static_cast<int32_t>( rgb.g ), 0, 255 ),
                              std::clamp( static_cast<int32_t>( rgb.b ), 0, 255 ) );
        }

        // Moves the color in the direction of another one, the value is 0 .. 256.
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

        // Layers of the floor are transparent images. Their colors are already multiplied by the opacity which is in the highest byte. This function puts one more color
        // above everything that has been drawn there. The value is 0 .. 256.
        void cover( Color & target, const Color color, const uint32_t value )
        {
            const uint32_t redBlue = ( ( target & 0xFF00FFU ) * ( 256U - value ) + ( color & 0xFF00FFU ) * value ) >> 8U;
            const uint32_t green = ( ( target & 0x00FF00U ) * ( 256U - value ) + ( color & 0x00FF00U ) * value ) >> 8U;
            const uint32_t opacity = 255U - ( ( ( 255U - ( target >> 24U ) ) * ( 256U - value ) ) >> 8U );
            target = ( opacity << 24U ) | ( redBlue & 0xFF00FFU ) | ( green & 0x00FF00U );
        }

        // The same for a shadow: the value is how much light is left, 0 .. 256.
        void coverByShadow( Color & target, const uint32_t light )
        {
            cover( target, 0, 256U - std::min( light, 256U ) );
        }

        // The palette of the game as true colors and tables for the opposite conversion.
        struct PaletteTables
        {
            std::array<Color, 256> colors{};
            // The most similar color, 6 bits per channel.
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

                std::array<float, 256> linear{};
                for ( size_t i = 0; i < linear.size(); ++i ) {
                    linear[i] = std::pow( static_cast<float>( i ) / 255.0F, 2.2F );
                }

                const auto toLab = [&linear]( const size_t red, const size_t green, const size_t blue ) {
                    const float r = linear[red];
                    const float g = linear[green];
                    const float b = linear[blue];
                    const float l = std::cbrt( 0.4122F * r + 0.5363F * g + 0.0514F * b );
                    const float m = std::cbrt( 0.2119F * r + 0.6807F * g + 0.1074F * b );
                    const float s = std::cbrt( 0.0883F * r + 0.2817F * g + 0.6300F * b );
                    // Differences of colors are more noticeable than differences of brightness on small areas.
                    return Lab{ 0.2104F * l + 0.7936F * m - 0.0040F * s, 1.25F * ( 1.9780F * l - 2.4286F * m + 0.4506F * s ),
                                1.25F * ( 0.0259F * l + 0.7828F * m - 0.8087F * s ) };
                };

                // Brightness and 2 differences of colors. It is less precise but it is possible to mix such values.
                const auto toTone = []( const float r, const float g, const float b ) {
                    const float brightness = 0.30F * r + 0.59F * g + 0.11F * b;
                    return Lab{ brightness, 0.85F * ( r - brightness ), 0.60F * ( b - brightness ) };
                };

                std::vector<uint8_t> ids;
                std::vector<Lab> labs;
                std::vector<Lab> tones;

                for ( size_t i = 0; i < palette.size(); ++i ) {
                    colors[i] = makeColor( palette[i].r, palette[i].g, palette[i].b );

                    // Do not use technical colors and colors that are changed by the animation of the palette.
                    if ( ( i >= 10 && i < 214 ) || ( i >= 242 && i < 246 ) ) {
                        ids.push_back( static_cast<uint8_t>( i ) );
                        labs.push_back( toLab( palette[i].r, palette[i].g, palette[i].b ) );
                        tones.push_back( toTone( palette[i].r, palette[i].g, palette[i].b ) );
                    }
                }
                // Black.
                ids.push_back( 0 );
                labs.push_back( toLab( 0, 0, 0 ) );
                tones.push_back( toTone( 0, 0, 0 ) );

                nearest.resize( 64 * 64 * 64 );

                constexpr size_t candidateCount{ 20 };
                std::vector<std::pair<float, uint8_t>> order( ids.size() );

                for ( size_t cell = 0; cell < 32 * 32 * 32; ++cell ) {
                    const size_t red = cell >> 10U;
                    const size_t green = ( cell >> 5U ) & 31U;
                    const size_t blue = cell & 31U;

                    const Lab tone = toTone( static_cast<float>( red * 8 ) + 3.5F, static_cast<float>( green * 8 ) + 3.5F, static_cast<float>( blue * 8 ) + 3.5F );
                    for ( size_t i = 0; i < ids.size(); ++i ) {
                        const float dl = tones[i].l - tone.l;
                        const float da = tones[i].a - tone.a;
                        const float db = tones[i].b - tone.b;
                        order[i] = { dl * dl + da * da + db * db, static_cast<uint8_t>( i ) };
                    }
                    std::partial_sort( order.begin(), order.begin() + candidateCount, order.end() );

                    // The best color for every smaller cell.
                    for ( size_t part = 0; part < 8; ++part ) {
                        const size_t r = red * 2 + ( part >> 2U );
                        const size_t g = green * 2 + ( ( part >> 1U ) & 1U );
                        const size_t b = blue * 2 + ( part & 1U );
                        const Lab lab = toLab( r * 4 + 2, g * 4 + 2, b * 4 + 2 );

                        float best = 1000000.0F;
                        size_t bestIndex = 0;
                        for ( size_t i = 0; i < candidateCount; ++i ) {
                            const Lab & other = labs[order[i].second];
                            const float dl = other.l - lab.l;
                            const float da = other.a - lab.a;
                            const float db = other.b - lab.b;
                            const float distance = dl * dl + da * da + db * db;
                            if ( distance < best ) {
                                best = distance;
                                bestIndex = order[i].second;
                            }
                        }
                        nearest[r * 4096 + g * 64 + b] = ids[bestIndex];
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
                pixels.assign( static_cast<size_t>( width ) * static_cast<size_t>( height ), opaque );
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
            // Legs are as far from each other as possible in these frames: between the first and the second pose and after the second one.
            std::array<int32_t, 2> moveStrides{ 0, 0 };
            // Frames of the flight are played even if the creature does not move forward.
            bool isMoveInAir{ false };
            // How much lower these frames must be drawn.
            int32_t airDrop{ 0 };
            // The creature turns into something else to fly, so it does it only for long jumps.
            bool isShapeshifter{ false };
            // Up, sideways and down.
            std::array<std::vector<int32_t>, 3> melee;
            std::array<std::vector<int32_t>, 3> shooting;
            // The number of frames before the weapon reaches the target or before the shot. The last of them is the blow itself.
            std::array<int32_t, 3> meleeContact{ 1, 1, 1 };
            std::array<int32_t, 3> shootingContact{ 1, 1, 1 };
            // The frame with a raised weapon. Enemies stand like this before the attack.
            std::array<int32_t, 3> meleeWindup{ 0, 0, 0 };
            std::array<int32_t, 3> shootingWindup{ 0, 0, 0 };
            // How far the weapon is from the center of the body at the moment of the blow aside.
            int32_t weaponReach{ 30 };
            // Where the weapon, the hand or the mouth is at the moment of the blow up and down: it is always aside of the body because everybody was drawn from the side.
            std::array<int32_t, 3> weaponSide{ 0, 0, 0 };
            std::vector<int32_t> wince;
        };

        // Returns the place of the highest part of the image for a blow up, and of the front part for a blow down.
        int32_t findWeaponSide( const fheroes2::Sprite & sprite, const bool isUp )
        {
            if ( sprite.empty() || sprite.singleLayer() ) {
                return sprite.x() + sprite.width() / 2;
            }

            const fheroes2::Rect roi = fheroes2::GetActiveROI( sprite );
            if ( !isUp ) {
                return sprite.x() + roi.x + roi.width - 5;
            }

            const uint8_t * transform = sprite.transform();
            int32_t sum = 0;
            int32_t count = 0;
            for ( int32_t y = roi.y; y < std::min( roi.y + 7, sprite.height() ); ++y ) {
                for ( int32_t x = roi.x; x < roi.x + roi.width; ++x ) {
                    // The shadow and empty places are not parts of the body.
                    if ( transform[y * sprite.width() + x] == 0 ) {
                        sum += x;
                        ++count;
                    }
                }
            }
            return sprite.x() + ( count > 0 ? sum / count : roi.x + roi.width / 2 );
        }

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
                const fheroes2::Sprite & sprite = getCreatureImage( images.icnId, static_cast<uint32_t>( frame ) );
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
            const int32_t standingOffset = getCreatureImage( images.icnId, static_cast<uint32_t>( images.idle.front() ) ).x() - images.centerX;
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
                const fheroes2::Sprite & sprite = getCreatureImage( images.icnId, static_cast<uint32_t>( frame ) );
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

            for ( size_t leg = 0; leg < 2; ++leg ) {
                const int32_t from = leg == 0 ? first : second;
                const int32_t to = leg == 0 ? second : first + count;

                int32_t best = ( from + to ) / 2;
                for ( int32_t i = from + ( to - from ) / 4; i <= to - ( to - from ) / 4; ++i ) {
                    if ( spread[static_cast<size_t>( i % count )] > spread[static_cast<size_t>( best % count )] ) {
                        best = i;
                    }
                }
                images.moveStrides[leg] = best % count;
            }
        }

        // The weapon is raised in the highest frame before the blow. Animals crouch instead.
        int32_t findWindup( const CreatureImages & images, const std::vector<int32_t> & frames, const int32_t contact, const bool isCrouching )
        {
            int32_t best = 0;
            int32_t bestTop = 0;
            for ( int32_t i = 0; i + 1 < std::min( contact, static_cast<int32_t>( frames.size() ) ); ++i ) {
                const int32_t top = getCreatureImage( images.icnId, static_cast<uint32_t>( frames[static_cast<size_t>( i )] ) ).y();
                if ( i == 0 || ( isCrouching ? top > bestTop : top <= bestTop ) ) {
                    best = i;
                    bestTop = top;
                }
            }
            return best;
        }

        // Own pictures have own colors.
        const std::array<Color, 256> & getSpriteColors( const fheroes2::Sprite & sprite )
        {
            const std::array<Color, 256> * colors = getArtColors( sprite );
            return colors != nullptr ? *colors : getPalette().colors;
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

            const int32_t count = static_cast<int32_t>( getCreatureImageCount( images.icnId ) );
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

            const std::array<int, 3> meleeStates{ Monster_Info::MELEE_TOP, Monster_Info::MELEE_FRONT, Monster_Info::MELEE_BOT };
            const std::array<int, 3> shootingStates{ Monster_Info::RANG_TOP, Monster_Info::RANG_FRONT, Monster_Info::RANG_BOT };
            for ( size_t i = 0; i < 3; ++i ) {
                images.meleeContact[i] = std::max( static_cast<int32_t>( getFrames( meleeStates[i] ).size() ), 1 );
                images.shootingContact[i] = std::max( static_cast<int32_t>( getFrames( shootingStates[i] ).size() ), 1 );

                const bool isCrouching = monsterId == Monster::WOLF || monsterId == Monster::BOAR;
                images.meleeWindup[i] = findWindup( images, images.melee[i], images.meleeContact[i], isCrouching );
                images.shootingWindup[i] = findWindup( images, images.shooting[i], images.shootingContact[i], isCrouching );
            }

            const fheroes2::Sprite & sprite = getCreatureImage( images.icnId, static_cast<uint32_t>( images.idle.front() ) );
            if ( !sprite.empty() && !sprite.singleLayer() ) {
                const fheroes2::Rect roi = fheroes2::GetActiveROI( sprite );
                images.width = std::max( roi.width, 8 );
                images.height = std::max( -( sprite.y() + roi.y ), 16 );
                images.centerX = sprite.x() + roi.x + roi.width / 2;
            }

            if ( !images.melee[1].empty() ) {
                const int32_t frame = images.melee[1][static_cast<size_t>( std::min( images.meleeContact[1], static_cast<int32_t>( images.melee[1].size() ) ) - 1 )];
                const fheroes2::Sprite & blow = getCreatureImage( images.icnId, static_cast<uint32_t>( frame ) );
                images.weaponReach = blow.x() + blow.width() - images.centerX;
            }

            for ( const size_t i : { 0U, 2U } ) {
                if ( !images.melee[i].empty() ) {
                    const int32_t frame = images.melee[i][static_cast<size_t>( std::min( images.meleeContact[i], static_cast<int32_t>( images.melee[i].size() ) ) - 1 )];
                    images.weaponSide[i] = findWeaponSide( getCreatureImage( images.icnId, static_cast<uint32_t>( frame ) ), i == 0 ) - images.centerX;
                }
            }

            images.isShapeshifter = monsterId == Monster::VAMPIRE || monsterId == Monster::VAMPIRE_LORD;
            images.isMoveInAir = data.isFlying && monsterId != Monster::GHOST;
            if ( images.isMoveInAir ) {
                int32_t bottom = std::numeric_limits<int32_t>::min();
                for ( const int32_t frame : images.move ) {
                    const fheroes2::Sprite & moveSprite = getCreatureImage( images.icnId, static_cast<uint32_t>( frame ) );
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

        // What creatures are made of. It decides how they are destroyed and what stays on the floor.
        enum class Matter : uint8_t
        {
            FLESH,
            // Walking corpses.
            ROT,
            BONE,
            // Bandages and dust.
            CLOTH,
            STONE,
            FIRE,
            // Air and ghosts.
            MIST,
            // Genies and sprites.
            MAGIC
        };

        Matter getMatter( const int32_t monsterId )
        {
            switch ( monsterId ) {
            case Monster::ZOMBIE:
            case Monster::MUTANT_ZOMBIE:
                return Matter::ROT;
            case Monster::SKELETON:
            case Monster::LICH:
            case Monster::POWER_LICH:
            case Monster::BONE_DRAGON:
                return Matter::BONE;
            case Monster::MUMMY:
            case Monster::ROYAL_MUMMY:
                return Matter::CLOTH;
            case Monster::GARGOYLE:
            case Monster::EARTH_ELEMENT:
            case Monster::IRON_GOLEM:
            case Monster::STEEL_GOLEM:
                return Matter::STONE;
            case Monster::FIRE_ELEMENT:
            case Monster::PHOENIX:
                return Matter::FIRE;
            case Monster::GHOST:
            case Monster::AIR_ELEMENT:
            case Monster::WATER_ELEMENT:
                return Matter::MIST;
            case Monster::GENIE:
            case Monster::SPRITE:
                return Matter::MAGIC;
            default:
                return Matter::FLESH;
            }
        }

        // What flies out of a wound and stays on the floor.
        Color getBloodColor( const Matter matter )
        {
            switch ( matter ) {
            case Matter::ROT:
                return makeColor( 84, 104, 26 );
            case Matter::BONE:
                return makeColor( 206, 196, 170 );
            case Matter::CLOTH:
                return makeColor( 176, 146, 92 );
            case Matter::STONE:
                return makeColor( 116, 104, 96 );
            case Matter::FIRE:
                return makeColor( 255, 160, 40 );
            case Matter::MIST:
                return makeColor( 190, 226, 255 );
            case Matter::MAGIC:
                return makeColor( 160, 190, 255 );
            default:
                return makeColor( 176, 10, 14 );
            }
        }

        bool isLiquid( const Matter matter )
        {
            return matter == Matter::FLESH || matter == Matter::ROT;
        }

        // The color of the border of a wound.
        Color getWoundColor( const Matter matter )
        {
            switch ( matter ) {
            case Matter::ROT:
                return makeColor( 44, 58, 14 );
            case Matter::BONE:
                return makeColor( 58, 40, 40 );
            case Matter::CLOTH:
                return makeColor( 60, 42, 26 );
            case Matter::STONE:
                return makeColor( 30, 22, 22 );
            case Matter::FIRE:
                return makeColor( 255, 236, 160 );
            case Matter::MIST:
                return makeColor( 230, 246, 255 );
            case Matter::MAGIC:
                return makeColor( 236, 226, 255 );
            default:
                return makeColor( 110, 8, 12 );
            }
        }

        // The inner part of the body is visible through deep wounds. Everything else is just empty, for example skeletons.
        bool hasInside( const Matter matter )
        {
            return matter != Matter::BONE && matter != Matter::MIST;
        }

        Color getInsideColor( const Matter matter, const int32_t x, const int32_t y )
        {
            const float noise = 0.75F * getSmoothNoise( static_cast<float>( x ) / 3, static_cast<float>( y ) / 3, 1024, 21 ) + 0.25F * getNoise( x, y, 22 );
            // Ribs.
            const bool isBone = std::abs( x ) < 9 && ( y * 2 + std::abs( x ) + 400 ) % 9 < 2 && noise > 0.35F;
            switch ( matter ) {
            case Matter::ROT:
                return isBone ? makeColor( 170, 164, 116 ) : ( noise > 0.5F ? makeColor( 58, 66, 20 ) : makeColor( 34, 38, 14 ) );
            case Matter::CLOTH:
                return isBone ? makeColor( 150, 130, 96 ) : ( noise > 0.6F ? makeColor( 74, 54, 34 ) : makeColor( 34, 24, 18 ) );
            case Matter::STONE:
                return noise > 0.76F ? makeColor( 206, 84, 24 ) : ( noise > 0.5F ? makeColor( 50, 40, 38 ) : makeColor( 26, 20, 22 ) );
            case Matter::FIRE:
                return noise > 0.5F ? makeColor( 255, 236, 150 ) : makeColor( 255, 190, 70 );
            case Matter::MAGIC:
                return noise > 0.5F ? makeColor( 236, 240, 255 ) : makeColor( 150, 170, 255 );
            default:
                return isBone ? makeColor( 196, 168, 138 )
                              : ( noise > 0.6F ? makeColor( 112, 14, 16 ) : ( noise > 0.4F ? makeColor( 72, 6, 12 ) : makeColor( 44, 4, 10 ) ) );
            }
        }

        // The body of a creature which loses pixels when it is hurt. Coordinates are relative to the point where the creature stands (y is negative above the floor)
        // and they are always the same for a certain part of the body, no matter where the creature looks and which frame of the animation is shown.
        class Body
        {
        public:
            Body( const CreatureImages & images, const int32_t monsterId, const int32_t seed )
                : _monsterId( monsterId )
                , _matter( getMatter( monsterId ) )
            {
                const auto addFrames = [this, &images]( const std::vector<int32_t> & frames, const bool isMoving ) {
                    for ( size_t i = 0; i < frames.size(); ++i ) {
                        const fheroes2::Sprite & sprite = getCreatureImage( images.icnId, static_cast<uint32_t>( frames[i] ) );
                        if ( !sprite.empty() ) {
                            const int32_t left = isMoving ? images.moveOffsets[i] : sprite.x() - images.centerX;
                            _left = std::min( _left, left );
                            _top = std::min( _top, sprite.y() );
                            _right = std::max( _right, left + sprite.width() );
                            _bottom = std::max( _bottom, sprite.y() + sprite.height() );
                        }
                    }
                };

                addFrames( images.idle, false );
                addFrames( images.move, true );
                addFrames( images.wince, false );
                for ( const std::vector<int32_t> & frames : images.gestures ) {
                    addFrames( frames, false );
                }
                for ( const std::vector<int32_t> & frames : images.melee ) {
                    addFrames( frames, false );
                }
                for ( const std::vector<int32_t> & frames : images.shooting ) {
                    addFrames( frames, false );
                }

                // One more pixel around: there is no need to check borders while working with neighbours.
                --_left;
                --_top;
                ++_right;
                ++_bottom;
                _width = _right - _left;

                const size_t size = static_cast<size_t>( _width ) * static_cast<size_t>( _bottom - _top );
                _states.assign( size, State::WHOLE );
                _heat.assign( size, 0 );
                _isSolid.assign( size, 0 );
                _strength.assign( size, 0.0F );

                const fheroes2::Sprite & sprite = getCreatureImage( images.icnId, static_cast<uint32_t>( images.idle.front() ) );
                const int32_t spriteLeft = sprite.x() - images.centerX;
                for ( int32_t y = 0; y < sprite.height(); ++y ) {
                    for ( int32_t x = 0; x < sprite.width(); ++x ) {
                        if ( sprite.singleLayer() || sprite.transform()[y * sprite.width() + x] == 0 ) {
                            _isSolid[_getIndex( spriteLeft + x, sprite.y() + y )] = 1;
                            ++_solidCount;
                        }
                    }
                }

                _isDeep.assign( size, 0 );
                for ( int32_t y = _top + 2; hasInside( _matter ) && y < _bottom - 2; ++y ) {
                    for ( int32_t x = _left + 2; x < _right - 2; ++x ) {
                        const int32_t depth = getNoise( x / 2, y / 2, seed + 5 ) < 0.5F ? 3 : 4;
                        bool isDeep = _isSolidAt( x, y ) && _isSolidAt( x, y - 3 ) && _isSolidAt( x, y + 3 );
                        for ( int32_t i = 1; i <= depth && isDeep; ++i ) {
                            isDeep = _isSolidAt( x - i, y ) && _isSolidAt( x + i, y );
                        }
                        _isDeep[_getIndex( x, y )] = isDeep ? 1 : 0;
                    }
                }

                const float bodyHeight = static_cast<float>( images.height );
                // Giants have bigger wounds.
                const float grain = std::clamp( bodyHeight / 60.0F, 0.9F, 2.0F );
                // Heads of big animals are in front of them.
                const float headX = images.isWide ? static_cast<float>( images.width ) * 0.30F : 0.0F;
                const float headY = -0.80F * bodyHeight;
                const float headRadius = std::max( bodyHeight * 0.26F, 8.0F );

                for ( int32_t y = _top; y < _bottom; ++y ) {
                    for ( int32_t x = _left; x < _right; ++x ) {
                        const float fx = static_cast<float>( x );
                        const float fy = static_cast<float>( y );
                        // Clumps of pixels: holes and bites instead of a uniform noise.
                        float strength = 0.62F * getSmoothNoise( fx / ( 7.0F * grain ), fy / ( 6.0F * grain ), 1024, seed )
                                         + 0.28F * getSmoothNoise( fx / 2.7F, fy / 2.7F, 1024, seed + 1 ) + 0.10F * getNoise( x, y, seed + 2 );

                        // The face is the most important part, and the creature must stand on something.
                        const float distance = std::hypot( fx - headX, fy - headY ) / headRadius;
                        strength += 0.60F * std::exp( -distance * distance );
                        if ( fy > -0.40F * bodyHeight ) {
                            strength += 0.17F;
                        }
                        // Everything starts from the silhouette.
                        if ( !_isSolidAt( x - 2, y ) || !_isSolidAt( x + 2, y ) || !_isSolidAt( x, y - 2 ) ) {
                            strength -= 0.10F;
                        }
                        // Other frames have something in this place. It is not worse than the rest of the body, see below.
                        if ( !_isSolidAt( x, y ) ) {
                            strength += 0.60F;
                        }
                        _strength[_getIndex( x, y )] = strength;
                    }
                }

                // The middle of every part is the last one to disappear, so arms and legs become thin but they are still connected with the body.
                for ( int32_t y = _top; y < _bottom; ++y ) {
                    int32_t start = _left;
                    for ( int32_t x = _left; x < _right; ++x ) {
                        if ( _isSolidAt( x, y ) ) {
                            continue;
                        }
                        const float half = static_cast<float>( x - start ) / 2;
                        for ( int32_t i = start; i < x; ++i ) {
                            const float distance = std::fabs( static_cast<float>( i - start ) + 0.5F - half );
                            _strength[_getIndex( i, y )] += 0.55F * std::max( 1.0F - distance / std::clamp( half, 1.5F, 9.0F ), 0.0F );
                        }
                        start = x + 1;
                    }
                }
            }

            int32_t getMonsterId() const
            {
                return _monsterId;
            }

            int32_t getSolidCount() const
            {
                return _solidCount;
            }

            int32_t getLostCount() const
            {
                return _lostCount;
            }

            Matter getMatterKind() const
            {
                return _matter;
            }

            // There is nothing to draw in this place.
            bool isEmpty( const int32_t x, const int32_t y ) const
            {
                return isLost( x, y ) && !isInside( x, y );
            }

            // The inner part of the body is visible here.
            bool isInside( const int32_t x, const int32_t y ) const
            {
                return _crumbling.empty() && isLost( x, y ) && _isDeep[_getIndex( x, y )] != 0;
            }

            bool isLost( const int32_t x, const int32_t y ) const
            {
                return _isInside( x, y ) && _states[_getIndex( x, y )] == State::LOST;
            }

            // The border of a hole.
            bool isEdge( const int32_t x, const int32_t y ) const
            {
                return _isInside( x, y ) && _states[_getIndex( x, y )] == State::EDGE;
            }

            // 0 .. 255: a fresh wound glows.
            uint32_t getHeat( const int32_t x, const int32_t y ) const
            {
                return _isInside( x, y ) ? _heat[_getIndex( x, y )] : 0U;
            }

            // Removes the given number of pixels which are the weakest ones and the closest ones to the place of the blow.
            std::vector<fheroes2::Point> strike( const int32_t count, const bool hasPlace, const float placeX, const float placeY )
            {
                const auto getValue = [this, hasPlace, placeX, placeY]( const int32_t x, const int32_t y ) {
                    const float strength = _strength[_getIndex( x, y )];
                    return hasPlace ? strength + std::hypot( static_cast<float>( x ) - placeX, ( static_cast<float>( y ) - placeY ) * 0.7F ) / 42.0F : strength;
                };

                std::vector<float> values;
                values.reserve( static_cast<size_t>( std::max( _solidCount - _lostCount, 0 ) ) );
                for ( int32_t y = _top; y < _bottom; ++y ) {
                    for ( int32_t x = _left; x < _right; ++x ) {
                        const size_t index = _getIndex( x, y );
                        if ( _isSolid[index] != 0 && _states[index] != State::LOST ) {
                            values.push_back( getValue( x, y ) );
                        }
                    }
                }

                if ( count <= 0 || values.empty() ) {
                    return {};
                }

                const size_t position = std::min( static_cast<size_t>( count ), values.size() ) - 1;
                std::nth_element( values.begin(), values.begin() + static_cast<ptrdiff_t>( position ), values.end() );
                const float limit = values[position];

                // Other frames have pixels in places which are empty in the main one, they get the same holes.
                return _lose( [&getValue, limit]( const int32_t x, const int32_t y ) { return getValue( x, y ) <= limit; } );
            }

            void remove( const std::vector<fheroes2::Point> & points )
            {
                for ( const fheroes2::Point & point : points ) {
                    if ( !_isInside( point.x, point.y ) ) {
                        continue;
                    }
                    const size_t index = _getIndex( point.x, point.y );
                    if ( _isBorder( index ) || _states[index] == State::LOST ) {
                        continue;
                    }
                    _states[index] = State::LOST;
                    _order.push_back( index );
                    if ( _isSolid[index] != 0 ) {
                        ++_lostCount;
                    }
                }
            }

            // The last lost pixels return first.
            void restore( const int32_t count )
            {
                int32_t left = count;
                while ( left > 0 && !_order.empty() ) {
                    const size_t index = _order.back();
                    _order.pop_back();
                    if ( _isSolid[index] != 0 ) {
                        --left;
                        --_lostCount;
                    }
                    _states[index] = State::WHOLE;
                    _updateEdge( index );
                    for ( const size_t neighbour : _getNeighbours( index ) ) {
                        _updateEdge( neighbour );
                    }
                }
            }

            void startCrumbling( const float directionX, const float directionY )
            {
                _crumbling.assign( _states.size(), 0.0F );
                float lowest = 1000000.0F;
                float highest = -1000000.0F;
                for ( int32_t y = _top; y < _bottom; ++y ) {
                    for ( int32_t x = _left; x < _right; ++x ) {
                        const size_t index = _getIndex( x, y );
                        // The side of the blow is the first one.
                        const float value = ( static_cast<float>( x ) * directionX + static_cast<float>( y ) * directionY ) / 30.0F + _strength[index] * 0.9F;
                        _crumbling[index] = value;
                        if ( _isSolid[index] != 0 ) {
                            lowest = std::min( lowest, value );
                            highest = std::max( highest, value );
                        }
                    }
                }
                for ( float & value : _crumbling ) {
                    value = ( value - lowest ) / std::max( highest - lowest, 0.01F );
                }
            }

            // The progress is 0 .. 1.
            std::vector<fheroes2::Point> crumble( const float progress )
            {
                if ( _crumbling.empty() ) {
                    return {};
                }
                return _lose( [this, progress]( const int32_t x, const int32_t y ) { return progress >= 1 || _crumbling[_getIndex( x, y )] <= progress; } );
            }

            void update( const double deltaTime )
            {
                if ( _hotTime <= 0 ) {
                    return;
                }
                _hotTime -= deltaTime;
                _coolingRest += deltaTime * 255.0 / heatDuration;
                const uint8_t change = static_cast<uint8_t>( std::min( _coolingRest, 255.0 ) );
                _coolingRest -= change;
                for ( uint8_t & heat : _heat ) {
                    heat = static_cast<uint8_t>( heat > change ? heat - change : 0 );
                }
            }

        private:
            enum class State : uint8_t
            {
                WHOLE,
                EDGE,
                LOST
            };

            static constexpr double heatDuration{ 520 };

            bool _isInside( const int32_t x, const int32_t y ) const
            {
                return x >= _left && y >= _top && x < _right && y < _bottom;
            }

            size_t _getIndex( const int32_t x, const int32_t y ) const
            {
                return static_cast<size_t>( y - _top ) * static_cast<size_t>( _width ) + static_cast<size_t>( x - _left );
            }

            bool _isSolidAt( const int32_t x, const int32_t y ) const
            {
                return _isInside( x, y ) && _isSolid[_getIndex( x, y )] != 0;
            }

            // Only for pixels which are not at the border of the image: those are never lost.
            std::array<size_t, 4> _getNeighbours( const size_t index ) const
            {
                const size_t line = static_cast<size_t>( _width );
                return { index - 1, index + 1, index - line, index + line };
            }

            bool _isBorder( const size_t index ) const
            {
                const size_t line = static_cast<size_t>( _width );
                return index < line || index + line >= _states.size() || index % line == 0 || index % line == line - 1;
            }

            void _updateEdge( const size_t index )
            {
                if ( _states[index] == State::LOST || _isBorder( index ) ) {
                    return;
                }
                const std::array<size_t, 4> neighbours = _getNeighbours( index );
                const bool isEdge = std::any_of( neighbours.begin(), neighbours.end(), [this]( const size_t neighbour ) { return _states[neighbour] == State::LOST; } );
                _states[index] = isEdge ? State::EDGE : State::WHOLE;
            }

            template <typename Condition>
            std::vector<fheroes2::Point> _lose( const Condition & condition )
            {
                std::vector<fheroes2::Point> lost;
                for ( int32_t y = _top + 1; y < _bottom - 1; ++y ) {
                    for ( int32_t x = _left + 1; x < _right - 1; ++x ) {
                        const size_t index = _getIndex( x, y );
                        if ( _states[index] == State::LOST || !condition( x, y ) ) {
                            continue;
                        }
                        _states[index] = State::LOST;
                        _order.push_back( index );
                        if ( _isSolid[index] != 0 ) {
                            ++_lostCount;
                        }
                        lost.emplace_back( x, y );
                    }
                }

                for ( const fheroes2::Point & point : lost ) {
                    for ( const size_t neighbour : _getNeighbours( _getIndex( point.x, point.y ) ) ) {
                        _updateEdge( neighbour );
                        _heat[neighbour] = 255;
                    }
                }
                if ( !lost.empty() ) {
                    _hotTime = heatDuration + 40;
                }
                return lost;
            }

            int32_t _monsterId{ 0 };
            Matter _matter{ Matter::FLESH };
            int32_t _left{ 0 };
            int32_t _top{ 0 };
            int32_t _right{ 0 };
            int32_t _bottom{ 0 };
            int32_t _width{ 0 };

            std::vector<State> _states;
            std::vector<uint8_t> _heat;
            // Pixels of the standing creature.
            std::vector<uint8_t> _isSolid;
            // Pixels which are far from the silhouette.
            std::vector<uint8_t> _isDeep;
            // Weak pixels disappear first.
            std::vector<float> _strength;
            std::vector<float> _crumbling;
            std::vector<size_t> _order;

            int32_t _solidCount{ 0 };
            int32_t _lostCount{ 0 };
            double _hotTime{ 0 };
            double _coolingRest{ 0 };
        };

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
            // Legs are moving. It is only for the hero who moves freely, others have a path.
            bool isStriding{ false };
            // How long the free hero has been almost standing.
            double slowTime{ 0 };
            // How long the creature has been standing.
            double restTime{ 10000 };
            // How strong the movement is visible: 0 is standing, 1 is running.
            float motion{ 0 };
            // The body leans forward while running and swings a bit after a stop. This is the horizontal shift of a pixel for every pixel of its height.
            float lean{ 0 };
            float leanSpeed{ 0 };
            // 1 is looking right, -1 is looking left. Everything between them is turning around.
            float turn{ 1 };
            bool isTurnReady{ false };
            // The way since the last picture which was left behind, see Echo.
            float echoWay{ 0 };

            // The attack: a short swing back, a fast blow and everything after it. The direction has the length of 1.
            double strikeTime{ -1 };
            // The moment of the blow.
            double strikeImpact{ 60 };
            float strikeX{ 0 };
            float strikeY{ 0 };
            // How far the body goes forward, in pixels. It is negative for shooters: the shot pushes them back.
            float strikePower{ 0 };
            // How far the body goes aside, so the weapon hits the one who is above or below.
            float strikeSide{ 0 };
            int32_t strikeContact{ 1 };
            // The weapon can be raised before the attack.
            int32_t strikeFirst{ 0 };
            float strikeSwing{ 0 };

            // The hero falls to a new floor.
            double dropTime{ -1 };

            // An enemy which is going to attack raises its weapon and waits: 0 is a usual pose, 1 is ready.
            float windup{ 0 };
            // When the current intent was announced.
            double intentTime{ 0 };
            const std::vector<int32_t> * windupFrames{ nullptr };
            int32_t windupFrame{ 0 };

            // The body is pushed out of its place and returns like on a spring. The speed is in pixels per second.
            float shiftX{ 0 };
            float shiftY{ 0 };
            float shiftSpeedX{ 0 };
            float shiftSpeedY{ 0 };
            // Above 0: pressed from above, it is low and wide. Below 0: pressed from a side, it is narrow and tall.
            float squash{ 0 };
            float squashSpeed{ 0 };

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
            double deathDuration{ 400 };
            // The body falls apart in this pose.
            int32_t deathFrame{ 0 };

            // It exists only if the creature was hurt.
            std::shared_ptr<Body> body;
            // The health which the body corresponds to.
            int32_t bodyHp{ 0 };
            // The last blow.
            float blowX{ 0 };
            float blowY{ 0 };
            Element blowElement{ Element::PHYSICAL };
            // The usual one is 1.
            float blowPower{ 1 };
            // The last blow was much stronger than it was necessary: the body bursts into pieces.
            bool isShattered{ false };
            // The place of the explosion which killed the creature.
            bool isBlasted{ false };
            float blastX{ 0 };
            float blastY{ 0 };
        };

        // A pixel which was knocked out of a creature.
        enum class GrainKind : uint8_t
        {
            // Falls and stays on the floor.
            SOLID,
            // Burns and becomes ash.
            EMBER,
            // A blue shard which jumps better.
            ICE,
            // Flows down and leaves a green drop.
            DROP,
            // Shines and disappears.
            LIGHT,
            // A drop which leaves a stain.
            BLOOD
        };

        // The time between the beginning of an attack and the blow. It must be short: the player has to feel that the creature obeys at once.
        constexpr double strikeDuration{ 62 };
        constexpr double flashDuration{ 60 };

        // Long flights take almost the same time as short ones.
        double getDashDuration( const Event & event )
        {
            return std::clamp( std::hypot( event.to.x - event.from.x, event.to.y - event.from.y ) * 48.0, 110.0, 200.0 );
        }

        // In pixels per second per second.
        constexpr float grainGravity{ 560 };

        struct Grain
        {
            // The place on the floor and the height above it.
            float x{ 0 };
            float y{ 0 };
            float z{ 0 };
            float speedX{ 0 };
            float speedY{ 0 };
            float speedZ{ 0 };
            // The height of the heap in this place.
            float bottom{ 0 };
            Color color{ 0 };
            float life{ 1 };
            float maxLife{ 1 };
            GrainKind kind{ GrainKind::SOLID };
            int8_t size{ 1 };
            int8_t bouncesLeft{ 2 };
        };

        // Pixels which lie on the floor. They are kept to draw them again if the tile is changed.
        struct Debris
        {
            int16_t x{ 0 };
            int16_t y{ 0 };
            Color color{ 0 };
            // It only changes the color of the floor.
            bool isStain{ false };
        };

        // A piece of a creature: it flies, spins, jumps over the floor and stays there.
        struct Chunk
        {
            static constexpr int32_t maxSize{ 15 };

            // 0 is an empty pixel.
            std::array<Color, static_cast<size_t>( maxSize ) * static_cast<size_t>( maxSize )> pixels{};
            int32_t width{ 0 };
            int32_t height{ 0 };

            float x{ 0 };
            float y{ 0 };
            float z{ 0 };
            float speedX{ 0 };
            float speedY{ 0 };
            float speedZ{ 0 };
            float angle{ 0 };
            float spin{ 0 };
            int32_t bouncesLeft{ 2 };
            GrainKind kind{ GrainKind::SOLID };
            Matter matter{ Matter::FLESH };

            // Coordinates are relative to the center.
            Color getPixel( const int32_t dx, const int32_t dy, const float cosine, const float sine ) const
            {
                const float fx = static_cast<float>( dx );
                const float fy = static_cast<float>( dy );
                const int32_t column = static_cast<int32_t>( std::lround( fx * cosine + fy * sine + static_cast<float>( width - 1 ) / 2 ) );
                const int32_t row = static_cast<int32_t>( std::lround( fy * cosine - fx * sine + static_cast<float>( height - 1 ) / 2 ) );
                if ( column < 0 || row < 0 || column >= width || row >= height ) {
                    return 0;
                }
                return pixels[static_cast<size_t>( row * maxSize + column )];
            }

            int32_t getRadius() const
            {
                return ( std::max( width, height ) * 3 + 3 ) / 4;
            }
        };

        // A stain which grows under a body.
        struct Pool
        {
            float x{ 0 };
            float y{ 0 };
            float radius{ 10 };
            Color color{ 0 };
            int32_t seed{ 0 };
            double time{ 0 };
            double duration{ 900 };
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

        // The picture of a shot, see World::shots.
        struct ShotVisual
        {
            Shot shot;
            // The place on the floor in pixels. The shot itself is above it.
            float x{ 0 };
            float y{ 0 };
            double age{ 0 };
        };

        // How high shots fly.
        constexpr float shotHeight{ 15 };

        struct Bolt
        {
            std::vector<fheroes2::Point> points;
            double time{ 0 };
            double duration{ 1 };
            Color color{ 0 };
        };

        // A part of an explosion: a ball which grows, becomes colder and falls apart.
        struct Puff
        {
            float x{ 0 };
            float y{ 0 };
            float speedX{ 0 };
            float speedY{ 0 };
            float radius{ 10 };
            // It starts from a negative value if the ball appears later.
            double time{ 0 };
            double duration{ 300 };
            Element element{ Element::FIRE };
            int32_t seed{ 0 };
            // Dark smoke instead of fire.
            bool isSmoke{ false };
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

        // A death which is worth to stop for: the time is almost stopped and the world becomes dark, except the place where it happens.
        struct Moment
        {
            bool isHero{ false };
            // The time can be slow only until the player makes the next turn.
            bool isSlow{ false };
            float x{ 0 };
            float y{ 0 };
            // This time is real, it does not slow down.
            double time{ 0 };
            double duration{ 0 };
            int32_t burstCount{ 0 };
        };

        // An artifact which the hero has just found and shows to everybody.
        struct Trophy
        {
            int32_t itemId{ 0 };
            double time{ 0 };
            double duration{ 0 };
        };

        constexpr double dropDuration{ 260 };

        // How much of the body of those who were thrown into deep water is not visible.
        constexpr int32_t swimDepth{ 20 };

        // The trace of a weapon in the air.
        enum class SlashKind : uint8_t
        {
            // A line forward: pikes and horns.
            THRUST,
            // An arc in front of the attacker: swords and axes.
            SWEEP,
            // Three cuts across the target.
            CLAWS,
            // Two rows of teeth.
            BITE,
            // A short thin line and a star at its end: daggers.
            STAB,
            // A heavy blow: clubs and fists.
            CRUSH
        };

        struct Slash
        {
            SlashKind kind{ SlashKind::SWEEP };
            // The place of the attacker and of the target.
            float fromX{ 0 };
            float fromY{ 0 };
            float toX{ 0 };
            float toY{ 0 };
            float size{ 24 };
            Color color{ 0 };
            // It starts from a negative value if the weapon is not there yet.
            double time{ 0 };
            double duration{ 150 };
            bool isMirrored{ false };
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

        bool isWallType( const TileType type )
        {
            return type == TileType::WALL || type == TileType::CRACKED_WALL || type == TileType::NOTHING;
        }
    }

    // ---------------------------------------------------------------- State of the view

    namespace
    {
        // A tile map of brightness from one static light, it is needed to stop the light at walls.
        // How far the light goes in every direction. It makes shadows which move smoothly together with the light.
        struct ShadowMap
        {
            static constexpr int32_t rayCount{ 512 };

            float x{ 0 };
            float y{ 0 };
            // The first value is repeated at the end.
            std::array<float, static_cast<size_t>( rayCount ) + 1> distances{};
        };

        // Shadows of a light which does not move. There is a value for every node of the light, see 'lightStep'.
        struct LightMask
        {
            int32_t firstColumn{ 0 };
            int32_t firstRow{ 0 };
            int32_t columns{ 0 };
            int32_t rows{ 0 };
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
        };

        struct SpriteStyle
        {
            bool isFlipped{ false };
            float scaleX{ 1 };
            float scaleY{ 1 };
            // Rows are shifted aside: it is a lean of the body. The value is for one row, the row of feet does not move.
            float lean{ 0 };
            int32_t feetRow{ 0 };
            // Columns are shifted up: it is a swing of an animal which gallops. The value is for one column, the middle one does not move.
            float pitch{ 0 };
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
            // How much fog is between the creature and the player. 1 is the same as on the floor. There is less fog above the row of feet.
            float fog{ 0 };
            // To see creatures well even in a dark place.
            float minLight{ 0 };
            // Rows below this one are under water.
            int32_t lastRow{ std::numeric_limits<int32_t>::max() };
            // Lost pixels are not drawn. The coordinates are the place of the left top corner of the sprite on the body.
            const Body * body{ nullptr };
            int32_t bodyX{ 0 };
            int32_t bodyY{ 0 };
        };

        // What to draw and where.
        struct Pose
        {
            const fheroes2::Sprite * sprite{ nullptr };
            double x{ 0 };
            double y{ 0 };
            SpriteStyle style;
        };

        // A picture of a fast creature which stays behind it for a moment.
        struct Echo
        {
            Pose pose;
            double time{ 0 };
            double duration{ 200 };
        };

        SlashKind getSlashKind( const int32_t monsterId )
        {
            switch ( monsterId ) {
            case Monster::PIKEMAN:
            case Monster::VETERAN_PIKEMAN:
            case Monster::CHAMPION:
            case Monster::CAVALRY:
            case Monster::UNICORN:
            case Monster::GOBLIN:
            case Monster::CENTAUR:
                return SlashKind::THRUST;
            case Monster::WOLF:
            case Monster::BOAR:
            case Monster::HYDRA:
            case Monster::GREEN_DRAGON:
            case Monster::RED_DRAGON:
            case Monster::BLACK_DRAGON:
            case Monster::BONE_DRAGON:
                return SlashKind::BITE;
            case Monster::ZOMBIE:
            case Monster::MUTANT_ZOMBIE:
            case Monster::MUMMY:
            case Monster::ROYAL_MUMMY:
            case Monster::VAMPIRE:
            case Monster::VAMPIRE_LORD:
            case Monster::GHOST:
            case Monster::GRIFFIN:
            case Monster::GARGOYLE:
            case Monster::PHOENIX:
            case Monster::ROC:
                return SlashKind::CLAWS;
            case Monster::ROGUE:
            case Monster::SPRITE:
            case Monster::ELF:
            case Monster::GRAND_ELF:
                return SlashKind::STAB;
            case Monster::OGRE:
            case Monster::OGRE_LORD:
            case Monster::TROLL:
            case Monster::WAR_TROLL:
            case Monster::CYCLOPS:
            case Monster::GIANT:
            case Monster::TITAN:
            case Monster::EARTH_ELEMENT:
            case Monster::IRON_GOLEM:
            case Monster::STEEL_GOLEM:
                return SlashKind::CRUSH;
            default:
                return SlashKind::SWEEP;
            }
        }

        // The index of the current frame in Visual::frames.
        size_t getFrameIndex( const Visual & visual )
        {
            const size_t count = visual.frames->size();
            size_t index = static_cast<size_t>( visual.frameTime / visual.frameDuration );

            if ( visual.strikeTime >= 0 ) {
                // Frames of the attack are not even in time: the swing is quick, the weapon stays in the target for a moment and returns slowly.
                constexpr double contactDuration{ 75 };
                constexpr double returnDuration{ 170 };
                const int32_t contact = visual.strikeContact;
                const int32_t rest = std::max( static_cast<int32_t>( count ) - contact, 1 );
                if ( visual.strikeTime < visual.strikeImpact ) {
                    // The weapon is already there when the target feels it.
                    const int32_t first = std::min( visual.strikeFirst, contact - 1 );
                    index = static_cast<size_t>(
                        std::min( first + static_cast<int32_t>( visual.strikeTime / ( visual.strikeImpact * 0.92 ) * ( contact - first ) ), contact - 1 ) );
                }
                else if ( visual.strikeTime < visual.strikeImpact + contactDuration ) {
                    index = static_cast<size_t>( contact - 1 );
                }
                else {
                    index
                        = static_cast<size_t>( contact + static_cast<int32_t>( ( visual.strikeTime - visual.strikeImpact - contactDuration ) / returnDuration * rest ) );
                }
            }

            return std::min( index, count - 1 );
        }

        // The movement of the body before the blow: the shift along the direction of the attack (1 is the place of the blow), and how much the body is pressed down.
        std::pair<float, float> getSwing( const Visual & visual )
        {
            constexpr float swingShift{ -0.30F };
            if ( visual.strikeTime < 0 ) {
                return { swingShift * visual.windup, 0.06F * visual.windup };
            }
            if ( visual.strikeTime >= visual.strikeImpact ) {
                return { 0.0F, 0.0F };
            }

            constexpr float swingPart{ 0.45F };
            const float progress = static_cast<float>( visual.strikeTime / visual.strikeImpact );
            if ( progress < swingPart ) {
                const float part = std::max( 1 - ( 1 - progress / swingPart ) * ( 1 - progress / swingPart ), visual.strikeSwing );
                return { swingShift * part, 0.10F * part };
            }
            const float part = ( progress - swingPart ) / ( 1 - swingPart );
            return { swingShift + ( 1 - swingShift ) * part * part, 0.10F - 0.16F * part };
        }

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

        // The aura of a transformed hero.
        Color getFamilyColor( const Family family )
        {
            switch ( family ) {
            case Family::FIRE:
                return makeColor( 255, 130, 30 );
            case Family::STORM:
                return makeColor( 110, 150, 255 );
            case Family::ICE:
                return makeColor( 150, 235, 255 );
            case Family::DEATH:
                return makeColor( 120, 230, 110 );
            case Family::GOLD:
                return makeColor( 255, 220, 70 );
            default:
                return makeColor( 235, 50, 30 );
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

        Color getScrollColor( const int32_t scroll )
        {
            switch ( static_cast<Scroll>( scroll ) ) {
            case Scroll::SIGHT:
                return makeColor( 255, 220, 90 );
            case Scroll::SHIELD:
                return makeColor( 90, 170, 255 );
            default:
                return makeColor( 255, 60, 50 );
            }
        }

        Color getProjectileColor( const Projectile kind )
        {
            switch ( kind ) {
            case Projectile::FIREBALL:
                return makeColor( 255, 190, 80 );
            case Projectile::MAGIC:
                return makeColor( 176, 176, 255 );
            case Projectile::ICE:
                return makeColor( 190, 245, 255 );
            case Projectile::LIGHTNING:
                return makeColor( 255, 240, 130 );
            case Projectile::BONE:
                return makeColor( 226, 216, 190 );
            case Projectile::ROCK:
                return makeColor( 150, 140, 128 );
            default:
                return makeColor( 220, 190, 140 );
            }
        }

        // Colors of an explosion from hot to cold.
        std::array<Color, 5> getExplosionColors( const Element element )
        {
            switch ( element ) {
            case Element::ICE:
                return { makeColor( 255, 255, 255 ), makeColor( 196, 244, 255 ), makeColor( 104, 196, 226 ), makeColor( 50, 116, 164 ), makeColor( 40, 60, 84 ) };
            case Element::POISON:
                return { makeColor( 240, 255, 190 ), makeColor( 176, 236, 80 ), makeColor( 96, 176, 40 ), makeColor( 48, 106, 34 ), makeColor( 34, 52, 30 ) };
            case Element::LIGHTNING:
                return { makeColor( 255, 255, 255 ), makeColor( 236, 240, 255 ), makeColor( 160, 190, 255 ), makeColor( 84, 100, 214 ), makeColor( 44, 44, 84 ) };
            case Element::HOLY:
                return { makeColor( 255, 255, 255 ), makeColor( 255, 246, 196 ), makeColor( 255, 220, 110 ), makeColor( 206, 150, 50 ), makeColor( 94, 74, 46 ) };
            default:
                return { makeColor( 255, 252, 220 ), makeColor( 255, 216, 96 ), makeColor( 248, 138, 28 ), makeColor( 178, 52, 14 ), makeColor( 60, 48, 46 ) };
            }
        }

        constexpr std::array<Color, 5> smokeColors{ makeColor( 150, 122, 176 ), makeColor( 104, 78, 134 ), makeColor( 70, 50, 98 ), makeColor( 44, 32, 64 ),
                                                    makeColor( 24, 18, 34 ) };

        // Ordered dithering: neighbouring pixels are rounded in different directions, so gradients of light are smooth.
        // This is for sprites, the values are 0 .. 8, 4 on the average.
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
        {
            // Do nothing.
        }

        World & world;
        const PaletteTables & palette;

        // ------------------------------------------------------------ Floor

        int32_t width{ 0 };
        int32_t height{ 0 };
        // The copy which is changed at the moment when the player sees it.
        std::vector<Cell> cells;
        std::vector<Pickup> pickups;
        std::vector<Fixture> fixtures;
        std::vector<Bomb> bombs;
        // One color for every transformation of the hero.
        std::vector<Color> auras;
        // Bombs which move need time for it.
        double bombTime{ 0 };
        // The shadow which follows the hero, see ItemInfo::hasShadow.
        bool hasShadow{ false };
        Pos shadowPos;
        float shadowX{ 0 };
        float shadowY{ 0 };

        // They change smoothly: 0 .. 1.
        std::vector<float> visibility;
        std::vector<float> exploration;
        std::vector<float> spikes;
        std::vector<float> bars;

        // Stones of the floor and walls in the real resolution of the screen. Only those tiles are kept which are used now.
        Ground ground;
        std::vector<std::unique_ptr<GroundTile>> groundTiles;
        uint32_t frameNumber{ 0 };
        // Everything else that does not move: doors, stairs, bones, stains. It is a transparent layer of the whole floor in pixels of the art.
        Surface decals;
        std::vector<uint8_t> isGroundReady;

        std::map<int32_t, LightMask> masks;
        // For lights which move, they are made for every frame.
        std::deque<LightMask> temporaryMasks;

        // ------------------------------------------------------------ Creatures and effects

        std::vector<Visual> visuals;
        std::vector<Grain> grains;
        std::vector<Chunk> chunks;
        std::vector<Pool> pools;
        // For every tile.
        std::vector<std::vector<Debris>> debris;
        std::vector<Particle> particles;
        std::vector<Flight> flights;
        HeroShots heroShots;
        // The blow of a creature without a bow: the direction and the time until it reaches the target.
        Pos blowDirection;
        double blowDelay{ -1 };
        std::vector<ShotHit> blowHits;
        std::vector<Bolt> bolts;
        std::vector<Puff> puffs;
        std::vector<Flash> flashes;
        std::vector<Wave> waves;
        // Animations of artifacts.
        PowerEffects powerEffects;
        std::vector<Slash> slashes;
        std::vector<Echo> echoes;
        std::vector<Label> labels;

        // ------------------------------------------------------------ Events

        std::vector<Event> queue;
        size_t queuePosition{ 0 };
        double stepTime{ 0 };
        double timeScale{ 1 };
        // See View::setTurnDuration() and View::setClockTime().
        double turnDuration{ 0 };
        double clockTime{ 0 };
        std::vector<ShotVisual> shotVisuals;

        // See View::setHeroMotion(). The speed is in pixels per millisecond.
        bool isHeroFree{ false };
        float heroSpeedX{ 0 };
        float heroSpeedY{ 0 };
        // Events of the current step which happen after the weapon or the projectile reaches its target.
        std::vector<Event> delayedEvents;
        double delayedTime{ 0 };
        double busyTime{ 0 };
        bool isSynchronized{ true };
        Pos blowFrom;
        // The hero uses his ability in this turn.
        bool isAbilityShown{ false };
        // The last explosion: creatures which die there are thrown away from its center.
        float blastX{ 0 };
        float blastY{ 0 };
        double blastTime{ -10000 };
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
        Color * output{ nullptr };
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
        Moment deathMoment;
        Trophy trophy;
        // The music returns after some silence.
        double silenceTime{ -1 };
        // The picture stops for a moment when a blow lands. The next action of the player always ends it.
        double freezeTime{ 0 };
        // Blows push the camera.
        double kickX{ 0 };
        double kickY{ 0 };
        double kickSpeedX{ 0 };
        double kickSpeedY{ 0 };
        // Light of the hero's torch: 0 - no fire, 1 - full.
        double torchRadius{ 0 };
        double torchPower{ 1 };
        double flicker{ 1 };
        float hurtPower{ 0 };
        // The magical torch which flies near the hero: the place under it, the height above the floor and speeds in pixels per millisecond.
        float flameX{ 0 };
        float flameY{ 0 };
        float flameZ{ 28 };
        float flameSpeedX{ 0 };
        float flameSpeedY{ 0 };
        // How far it has flown since the last spark of its trail.
        float flameWay{ 0 };
        // Where the pointer of the ring under the hero looks, in radians.
        float ringAngle{ 0 };
        // The place on the floor under the flame where the light comes from.
        float torchLightX{ 0 };
        float torchLightY{ 0 };
        float torchShift{ 0 };

        // Transparent layers above the floor in pixels of the art. The first one has sharp pixels and is above the fog, the second one is smooth: shadows and glow.
        Surface scene;
        Surface haze;
        // Everything that belongs to the floor, in pixels of the screen.
        std::vector<Color> background;
        // Random values 0 .. 1 which hide steps between similar dark colors.
        static constexpr size_t noiseShiftCount{ 4096 };
        std::vector<float> roundingNoise;

        // The fog is calculated for every 4th pixel of the art. Colors are already multiplied by the opacity.
        int32_t fogColumns{ 0 };
        int32_t fogRows{ 0 };
        std::vector<float> fogDensity;
        std::vector<float> fogRed;
        std::vector<float> fogGreen;
        std::vector<float> fogBlue;
        // How much of the floor is visible through the fog: 0 .. 1.
        std::vector<float> fogClear;
        // Creatures push the fog away and it comes back slowly. One value for every node of the light on the whole floor: 1 means no fog.
        std::vector<float> fogWake;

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

        const GroundLook & getLook() const
        {
            return getGroundLook( getGroundLookId( world.depth ) );
        }

        // Stones of walls for things which are made of them.
        Color getWallColor( const int32_t x, const int32_t y ) const
        {
            const GroundPixels & face = ground.getFace();
            const int32_t column = ( x * ground.getScale() ) % face.width;
            const int32_t row = std::clamp( y * ground.getScale(), 0, face.height - 1 );
            return opaque | ( face.colors[face.getIndex( column, row )] & 0xFFFFFFU );
        }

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

        const Visual * getVisual( const int32_t id ) const
        {
            const auto it = std::find_if( visuals.begin(), visuals.end(), [id]( const Visual & visual ) { return visual.actor.id == id; } );
            return it == visuals.end() ? nullptr : &*it;
        }

        // ------------------------------------------------------------ Parts, see below.

        void reset();
        void updateCells( const bool isEverything );
        void synchronize();
        Visual & addVisual( const Actor & actor );

        void bakeTile( const Pos & pos );

        void playEvent( const Event & event );
        void playStep();
        void playEverything();
        void updateQueue( const double deltaTime );
        void moveVisual( Visual & visual, const double deltaTime );
        void stopHeroMotion();
        void moveFreeHero( Visual & visual, const double deltaTime );
        bool isHeroWalking() const;
        void swingVisual( Visual & visual, const double deltaTime, const float speedX, const float speedY );
        void updateStrike( Visual & visual, const double deltaTime );
        void startMoment( const Visual & visual, const double duration );
        void updateMoment( const double deltaTime );
        double getMomentSpeed() const;
        float getMomentLight( const float x, const float y ) const;
        void applyMomentLight();
        void drawTrophy();
        void stopStrike( Visual & visual );
        void updateWindup( Visual & visual, const double deltaTime );
        void startStrike( Visual & visual, const Event & event );
        void takeBlow( Visual & visual, const float directionX, const float directionY, const float power );
        void freeze( const double duration );
        void addEcho( const Visual & visual, const Color color, const double duration );
        void addSmoke( const float x, const float y, const int32_t count, const float power );
        void showAbility( Visual & visual );
        void showAbilityHit( const Visual & visual, const float directionX, const float directionY );
        Color getEchoColor( const Visual & visual ) const;
        void makeFootstep( const Visual & visual );
        void land( const Visual & visual );
        void updateVisuals( const double deltaTime );
        int32_t getLostTarget( const Visual & visual ) const;
        void breakBody( Visual & visual );
        void updateBody( Visual & visual, const double deltaTime );
        void startDeath( Visual & visual );
        void addExplosion( const float x, const float y, const float radius, const Element element );
        void releasePixels( const Visual & visual, const std::vector<fheroes2::Point> & points, const bool isDeath );
        void updateGrains( const double deltaTime );
        void cutChunks( const Visual & visual, const Pose & pose, std::vector<uint8_t> & isFree, const std::vector<int32_t> & places, const float maxCount );
        void breakIntoChunks( const Visual & visual );
        void settleGrain( const Grain & grain );
        void bleed( const Visual & visual, const float directionX, const float directionY, const int32_t count, const float power );
        void addStain( const int32_t x, const int32_t y, const Color color );
        void updateChunks( const double deltaTime );
        void settleChunk( const Chunk & chunk );
        void updatePools( const double deltaTime );
        void paintDebris( const Debris & piece );
        void prepareTile( const Pos & pos );
        void updateEffects( const double deltaTime );
        void updateCamera( const double deltaTime );

        void startMove( Visual & visual, const Pos & from, const Pos & to, const int32_t kind );
        void addParticles( const float x, const float y, const float z, const int32_t count, const float speed, const Color start, const Color end, const float life,
                           const ParticleKind kind, const float gravity, const int32_t size );
        void addLabel( const float x, const float y, const std::string & text, const Color color, const bool isBig );
        void addDamageLabel( const float x, const float y, const int32_t amount, const Color color, const bool isBig );

        ShadowMap makeShadowMap( const float x, const float y, const float radius ) const;
        float getShadow( const ShadowMap & map, const float x, const float y ) const;
        LightMask makeMask( const float x, const float y, const float radius ) const;
        const LightMask & getMask( const Pos & pos, const float x, const float y, const float radius );
        void collectLights();
        void updateLight();
        void updateFog( const double deltaTime );
        void pushFog( const float x, const float y, const float radius, const float power );
        Rgb getLight( const float x, const float y ) const;
        // The color of a thing which is covered by the fog, 1 is the same amount as on the floor. The place is in pixels of the art.
        Color addFog( const Color color, const float x, const float y, const float part ) const;

        void prepareTiles();
        void drawTiles();
        void drawPuddle( const Pos & pos, const Color color, const Color border, const int32_t seed );
        void drawSpikes( const int32_t tileX, const int32_t tileY );
        void drawBars( const Pos & pos );
        void drawShadows();
        void drawMarks();
        void drawFloorObjects();
        void drawGlow( const float x, const float y, const float radius, const Color color, const uint32_t power );
        class ScreenPainter;

        void drawGlowingEffects();
        const fheroes2::Sprite & getArtifactImage( const int32_t itemId ) const;
        // Puts all layers together.
        void drawBackground();
        void drawBackgroundRow( const int32_t screenY );
        void drawMotes();

        // Everything below is drawn directly on the screen.

        int32_t toScreenX( const double x ) const
        {
            return static_cast<int32_t>( std::floor( ( x - viewX ) * scale + 0.5 ) );
        }

        int32_t toScreenY( const double y ) const
        {
            return static_cast<int32_t>( std::floor( ( y - viewY ) * scale + 0.5 ) );
        }

        void copyBackground( const int32_t fromX, const int32_t fromY, const int32_t toX, const int32_t toY );
        void fillScreen( const int32_t fromX, const int32_t fromY, const int32_t toX, const int32_t toY, const Color color );
        void blendScreen( const int32_t fromX, const int32_t fromY, const int32_t toX, const int32_t toY, const Color color, const uint32_t alpha );
        void drawBlock( const double x, const double y, const int32_t blockWidth, const int32_t blockHeight, const Color color, const uint32_t alpha = 256 );
        void drawSprite( const fheroes2::Sprite & sprite, const double x, const double y, const SpriteStyle & style );
        void drawIcon( const Icon icon, const double x, const double y, const uint32_t alpha );
        void drawTorchFlame( const float x, const float y, const float flameHeight, const float phase, const float power );
        void drawMagicTorch();
        void drawHeroRing();
        void drawScreenTorchFlame( const double x, const double y, const float flameHeight, const float phase );
        void drawScreenLine( const double fromX, const double fromY, const double toX, const double toY, const Color color, const uint32_t alpha );
        double getStepDuration( const Visual & visual ) const;
        void drawBall( const double x, const double y, const int32_t radius, const Color outside, const Color inside );
        bool getPose( const Visual & visual, Pose & pose ) const;
        void drawGrains();
        void drawChunks();
        void drawCreature( const Visual & visual );
        bool isSwimming( const Visual & visual ) const;
        void drawSwimmer( const Visual & visual );
        void drawDrips();
        void drawShadowOfHero();
        void drawPickup( const Pickup & pickup );
        void drawFixture( const Fixture & fixture );
        void drawKeg( const Pos & pos, const bool isBurning );
        void drawObjects();
        void drawSigns();
        void drawFireOnScreen( const double x, const double y, const float flameHeight, const int32_t seed );
        // Shots which fly across the room.
        void updateShots( const double deltaTime );
        void addShotLights();
        void drawShotShadows();
        void drawShots();
        void startFlight( const Flight & flight );
        std::vector<VisibleTarget> getVisibleTargets() const;
        void updateHeroStrikes( const double deltaTime );
        void endFlight( const Flight & flight );
        void drawPuffs();
        void drawSlashes();
        void drawEffects();
        void drawLabels();
        void drawPrices();
    };

    // ---------------------------------------------------------------- Floor

    void View::Data::reset()
    {
        width = world.floor.width;
        height = world.floor.height;
        cells = world.floor.cells;
        pickups = world.floor.pickups;
        fixtures = world.floor.fixtures;
        bombs = world.bombs;

        visibility.assign( cells.size(), 0.0F );
        exploration.assign( cells.size(), 0.0F );
        spikes.assign( cells.size(), 0.0F );
        bars.assign( cells.size(), 0.0F );
        for ( size_t i = 0; i < cells.size(); ++i ) {
            bars[i] = cells[i].type == TileType::CLOSED_BARS ? 1.0F : 0.0F;
        }

        groundTiles.clear();
        groundTiles.resize( cells.size() );
        decals.resize( width * tileSize, height * tileSize );
        std::fill( decals.pixels.begin(), decals.pixels.end(), 0 );
        isGroundReady.assign( cells.size(), 0 );
        fogWake.assign( static_cast<size_t>( ( width * tileSize ) >> lightShift ) * static_cast<size_t>( ( height * tileSize ) >> lightShift ), 0.0F );
        masks.clear();

        visuals.clear();
        grains.clear();
        chunks.clear();
        pools.clear();
        debris.clear();
        debris.resize( cells.size() );
        blastTime = -10000;
        particles.clear();
        flights.clear();
        heroShots.clear();
        blowDelay = -1;
        blowHits.clear();
        shotVisuals.clear();
        bolts.clear();
        puffs.clear();
        flashes.clear();
        powerEffects.clear();
        waves.clear();
        slashes.clear();
        echoes.clear();
        labels.clear();
        freezeTime = 0;
        deathMoment = {};
        trophy = {};
        silenceTime = -1;
        isHeroFree = false;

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
        fixtures = world.floor.fixtures;
        bombs = world.bombs;

        bombTime = 0;
        auras.clear();
        for ( const OwnedItem & item : world.items ) {
            const ItemInfo & info = getItem( item.itemId );
            if ( info.hasShadow ) {
                shadowPos = item.pos;
                if ( !hasShadow
                     || std::fabs( getCenterX( shadowPos ) - shadowX ) + std::fabs( getCenterY( shadowPos ) - shadowY ) > static_cast<float>( tileSize ) * 3.5F ) {
                    shadowX = getCenterX( shadowPos );
                    shadowY = getCenterY( shadowPos );
                }
                hasShadow = true;
            }
            if ( info.isTransformation ) {
                auras.push_back( getFamilyColor( info.family ) );
            }
        }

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

            if ( visual->actor.intent.type != actor->intent.type || visual->actor.intent.tiles != actor->intent.tiles ) {
                visual->intentTime = time;
            }
            visual->actor = *actor;
            visual->hp = actor->hp;
            visual->maxHp = actor->maxHp;

            if ( isHeroFree && actor->id == heroId ) {
                continue;
            }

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
        visual.bodyHp = actor.maxHp;
        visual.age = static_cast<double>( effectRandom.get( 0, 3000 ) );
        visual.gestureDelay = static_cast<double>( effectRandom.get( 800, 5000 ) );
        visual.isLookingLeft = actor.id == heroId ? actor.facing.x < 0 : world.hero.pos.x < actor.pos.x;
        visuals.push_back( std::move( visual ) );
        return visuals.back();
    }

    void View::Data::bakeTile( const Pos & pos )
    {
        const size_t cellIndex = getIndex( pos );
        isGroundReady[cellIndex] = 1;

        const TileType type = getType( pos );
        const int32_t startX = pos.x * tileSize;
        const int32_t startY = pos.y * tileSize;

        for ( int32_t y = 0; y < tileSize; ++y ) {
            std::fill_n( decals.getRow( startY + y ) + startX, tileSize, 0U );
        }

        if ( isWallType( type ) ) {
            return;
        }

        const auto isWallAt = [this, &pos]( const int32_t dx, const int32_t dy ) { return isWallType( getType( { pos.x + dx, pos.y + dy } ) ); };
        const bool isHorizontalPassage = isWallAt( 0, -1 ) && isWallAt( 0, 1 );
        const GroundLook & look = getLook();

        if ( type == TileType::STAIRS ) {
            // Steps go down into the darkness.
            constexpr int32_t stepCount{ 6 };
            for ( int32_t y = 4; y < 44; ++y ) {
                for ( int32_t x = 4; x < 44; ++x ) {
                    const int32_t step = ( x - 4 ) * stepCount / 40;
                    const int32_t inside = ( x - 4 ) % 7;
                    const bool isBorder = x < 6 || x > 41 || y < 7 || y > 41;
                    Color color = getWallColor( startX + x * 2, 6 + ( y % 24 ) );
                    if ( isBorder ) {
                        color = blend( color, toColor( look.wall.bright ), 100 );
                        if ( x == 4 || y == 4 || x == 43 || y == 43 || x == 6 || y == 7 ) {
                            color = darken( color, 90 );
                        }
                    }
                    else {
                        color = darken( color, static_cast<uint32_t>( std::max( 250 - step * 38, 20 ) ) );
                        if ( inside == 0 ) {
                            color = blend( color, toColor( look.wall.bright ), static_cast<uint32_t>( std::max( 150 - step * 26, 0 ) ) );
                        }
                        else if ( inside > 4 ) {
                            color = darken( color, 120 );
                        }
                        // The shadow of the upper border.
                        if ( y < 8 + step * 3 ) {
                            color = darken( color, 90 );
                        }
                    }
                    decals.at( startX + x, startY + y ) = color;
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
                            const bool isEdge = y == 2 || ( y == 1 && std::abs( x ) > 2 );
                            cover( decals.at( startX + holeX + x, startY + holeY + y ), isEdge ? makeColor( 200, 190, 180 ) : makeColor( 8, 6, 8 ), isEdge ? 90 : 256 );
                        }
                    }
                }
            }
        }
        else if ( type == TileType::CRUMBLING ) {
            // Loose plates with holes between them.
            for ( int32_t y = 0; y < tileSize; ++y ) {
                for ( int32_t x = 0; x < tileSize; ++x ) {
                    const int32_t noise = static_cast<int32_t>( getHash( ( startX + x ) / 3, ( startY + y ) / 3, 911 ) % 3 );
                    // Every tile consists of four plates of different size.
                    const int32_t splitX = 20 + static_cast<int32_t>( getHash( pos.x, pos.y, 912 ) % 9 );
                    const int32_t splitY = 20 + static_cast<int32_t>( getHash( pos.x, pos.y, 913 ) % 9 );
                    const int32_t edgeX = std::min( { x, tileSize - 1 - x, std::abs( x - splitX - ( y < splitY ? 0 : 4 ) ) } );
                    const int32_t edgeY = std::min( { y, tileSize - 1 - y, std::abs( y - splitY - ( x < splitX ? 0 : 3 ) ) } );
                    const int32_t edge = std::min( edgeX, edgeY ) - noise;
                    Color & color = decals.at( startX + x, startY + y );
                    if ( edge < 1 ) {
                        color = makeColor( 6, 4, 8 );
                    }
                    else if ( edge < 2 ) {
                        coverByShadow( color, 120 );
                    }
                    else {
                        cover( color, toColor( look.wall.bright ), edge < 4 ? 70 : 30 );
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
                    decals.at( startX + x, startY + y ) = toColor( rgb );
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
                        decals.at( startX + 18 + x, startY + ( isHorizontalPassage ? 12 : 21 ) + y )
                            = isHole ? makeColor( 20, 12, 4 )
                                     : ( isEdge ? makeColor( 150, 96, 20 ) : ( dx + dy < 0 ? makeColor( 255, 226, 110 ) : makeColor( 220, 166, 50 ) ) );
                    }
                }
            }
        }
        else if ( type == TileType::FLOOR ) {
            // Small things on the floor.
            const uint32_t kind = getHash( pos.x, pos.y, 900 + world.depth ) % 100;
            if ( kind < 6 && world.floor.theme == Theme::CRYPT ) {
                // Bones.
                static const std::array<const char *, 6> skull{ ".WWWW.", "WWWWWw", "WkWkWw", "WWkWww", ".WWww.", ".k.k.." };
                const int32_t x = 8 + static_cast<int32_t>( getHash( pos.x, pos.y, 905 ) % 24 );
                const int32_t y = 10 + static_cast<int32_t>( getHash( pos.x, pos.y, 906 ) % 18 );
                for ( int32_t dy = 0; dy < 6; ++dy ) {
                    for ( int32_t dx = 0; dx < 6; ++dx ) {
                        const char symbol = skull[static_cast<size_t>( dy )][dx];
                        if ( symbol != '.' ) {
                            decals.at( startX + x + dx, startY + y + dy )
                                = symbol == 'W' ? makeColor( 206, 198, 172 ) : ( symbol == 'w' ? makeColor( 146, 134, 108 ) : makeColor( 26, 20, 16 ) );
                        }
                    }
                }
                for ( int32_t i = 0; i < 9; ++i ) {
                    decals.at( startX + x + i - 6, startY + y + 9 + i / 4 ) = i == 0 || i == 8 ? makeColor( 206, 198, 172 ) : makeColor( 160, 150, 122 );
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

    void View::Data::addExplosion( const float x, const float y, const float radius, const Element element )
    {
        const int32_t count = std::min( 9 + static_cast<int32_t>( radius * 7 ), 34 );
        for ( int32_t i = 0; i < count; ++i ) {
            const float angle = effectRandom.get( 0.0F, 6.283F );
            const float distance = i == 0 ? 0.0F : std::sqrt( effectRandom.get( 0.0F, 1.0F ) ) * ( radius + 0.35F ) * static_cast<float>( tileSize );

            Puff puff;
            puff.x = x + std::cos( angle ) * distance * 0.65F;
            puff.y = y - 6 + std::sin( angle ) * distance * 0.55F;
            puff.speedX = std::cos( angle ) * distance * 1.5F;
            puff.speedY = std::sin( angle ) * distance * 1.2F - 26;
            puff.radius = i == 0 ? 27.0F : effectRandom.get( 9.0F, 20.0F );
            puff.time = -static_cast<double>( distance ) * 0.8;
            puff.duration = static_cast<double>( effectRandom.get( 230.0F, 460.0F ) );
            puff.element = element;
            puff.seed = effectRandom.getInt( 0, 10000 );
            puffs.push_back( puff );
        }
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

        if ( visual.frames != nullptr ) {
            // Nobody scratches his head while running.
            const CreatureImages & images = getCreatureImages( visual.actor.monsterId );
            if ( std::any_of( images.gestures.begin(), images.gestures.end(),
                              [&visual]( const std::vector<int32_t> & gesture ) { return &gesture == visual.frames; } ) ) {
                visual.frames = nullptr;
            }
        }
        if ( visual.path.empty() ) {
            // The next step is made with the other leg.
            visual.walked = std::round( visual.walked / static_cast<float>( tileSize ) ) * static_cast<float>( tileSize );
        }
        visual.path.push_back( point );

        if ( kind == 0 || kind == 1 ) {
            stopStrike( visual );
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

            const bool isHero = event.actorId == heroId;
            if ( event.value == 3 && isSeen ) {
                addEcho( *visual, getEchoColor( *visual ), 260 );
                visual->spawnTime = 0;
                if ( isHero && world.heroType == HeroType::ROGUE ) {
                    // Disappears in a cloud and jumps out of another one.
                    addSmoke( visual->x, visual->y, 9, 1.0F );
                    addSmoke( x, y, 11, 1.2F );
                    visual->spawnTime = 190;
                }
                else if ( isHero && world.heroType == HeroType::MAGE ) {
                    // A line of embers shows the way.
                    const float distance = std::max( std::hypot( x - visual->x, y - visual->y ), 1.0F );
                    for ( float way = 0; way < distance; way += 5 ) {
                        addParticles( visual->x + ( x - visual->x ) * way / distance, visual->y + ( y - visual->y ) * way / distance + 4, 16, 1, 34,
                                      makeColor( 255, 226, 120 ), makeColor( 210, 50, 10 ), 0.30F + 0.35F * way / distance, ParticleKind::SPARK, -70, 3 );
                    }
                    addParticles( x, y + 6, 14, 24, 120, makeColor( 255, 220, 110 ), makeColor( 220, 60, 10 ), 0.45F, ParticleKind::SPARK, -90, 2 );
                    flashes.push_back( { x, y, 170, { 1.4F, 0.8F, 0.3F }, 0, 300 } );
                    visual->spawnTime = 160;
                }
                else {
                    addParticles( visual->x, visual->y, 20, 26, 90, makeColor( 220, 170, 255 ), makeColor( 80, 30, 160 ), 0.5F, ParticleKind::SPARK, -40, 2 );
                    addParticles( x, y, 20, 26, 90, makeColor( 220, 170, 255 ), makeColor( 80, 30, 160 ), 0.5F, ParticleKind::SPARK, -40, 2 );
                    flashes.push_back( { x, y, 130, { 0.9F, 0.5F, 1.3F }, 0, 260 } );
                }
            }
            else if ( event.value == 1 && isSeen ) {
                // The first moment of a jump.
                visual->squashSpeed = 4.0F;
                visual->echoWay = 0;
                const float distance = std::max( std::hypot( x - visual->x, y - visual->y ), 1.0F );
                visual->leanSpeed += ( x - visual->x ) / distance * 4.0F;
                if ( isHero && isAbilityShown && world.heroType == HeroType::VAMPIRE ) {
                    addSmoke( visual->x, visual->y, 10, 1.0F );
                }
                else if ( !visual->actor.isFlying ) {
                    for ( int32_t i = 0; i < 3; ++i ) {
                        addParticles( visual->x, visual->y + 13, 0, 3, 40.0F + 25.0F * static_cast<float>( i ), makeColor( 160, 148, 134 ), makeColor( 74, 68, 62 ),
                                      0.45F, ParticleKind::DUST, 30, 3 );
                    }
                }
            }

            if ( isHero && event.value != 0 && isHeroFree ) {
                stopHeroMotion();
            }
            if ( !isHero || !isHeroFree ) {
                startMove( *visual, event.from, event.to, event.value );
            }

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

            startStrike( *visual, event );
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
            flight.fromY = getCenterY( event.from ) - 18;
            flight.toX = x;
            flight.toY = y - 16;
            if ( visual != nullptr && visual->strikeTime >= 0 && visual->strikePower < 0 && !isSkipping ) {
                // The bow must be drawn at first.
                flight.time = visual->strikeTime - visual->strikeImpact;
            }
            const double distance = static_cast<double>( std::hypot( flight.toX - flight.fromX, flight.toY - flight.fromY ) ) / tileSize;
            flight.duration = std::clamp( distance * 26.0, 60.0, 150.0 );

            if ( flight.kind == Projectile::LIGHTNING ) {
                Bolt bolt;
                bolt.points = { { static_cast<int32_t>( flight.fromX ), static_cast<int32_t>( flight.fromY ) },
                                { static_cast<int32_t>( flight.toX ), static_cast<int32_t>( flight.toY ) } };
                bolt.duration = 170;
                bolt.time = std::min( flight.time, 0.0 );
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
            visual->isShattered = event.value >= visual->hp + 2 || ( event.flag && event.value >= visual->hp );
            visual->hp = std::max( visual->hp - event.value, 0 );

            if ( !isSeen && !isHero ) {
                break;
            }

            visual->flashTime = flashDuration;
            visual->flashColor = event.element == Element::PHYSICAL || event.element == Element::HOLY ? makeColor( 255, 255, 255 ) : color;

            // The event knows the direction only if there was a real blow.
            const Pos source = event.from != event.to && getRange( event.from, event.to ) < 9 ? event.from : blowFrom;
            const float dx = x - getCenterX( source );
            const float dy = y - getCenterY( source );
            const float length = std::hypot( dx, dy );
            const bool isBlow = event.from != event.to && length > 1;
            const float power = std::min( 0.85F + 0.12F * static_cast<float>( event.value ), 1.7F ) + ( event.flag ? 0.5F : 0.0F );
            if ( length > 1 && length < static_cast<float>( tileSize ) * 9 ) {
                takeBlow( *visual, dx / length, dy / length, isBlow ? power : power * 0.6F );
                if ( isBlow ) {
                    const double kick = isHero ? 90 : ( event.flag ? 80 : 26 );
                    kickSpeedX += static_cast<double>( dx / length ) * kick;
                    kickSpeedY += static_cast<double>( dy / length ) * kick;
                    freeze( isHero ? 45 : ( event.flag || isAbilityShown ? 52 : 26 + 3 * std::min( event.value, 6 ) ) );
                }
            }
            if ( isAbilityShown && !isHero && isBlow ) {
                showAbilityHit( *visual, dx / length, dy / length );
            }
            visual->blowX = isBlow ? dx / length : 0.0F;
            visual->blowY = isBlow ? dy / length : 0.0F;
            visual->blowElement = event.element;
            visual->blowPower = power;
            if ( visual->hp > 0 ) {
                breakBody( *visual );
            }

            const CreatureImages & images = getCreatureImages( visual->actor.monsterId );
            // Nobody slides over the floor in this pose while he is walking.
            const bool isWalking = isHero ? isHeroWalking() : ( !visual->path.empty() && visual->path.front().kind == 0 );
            if ( !images.wince.empty() && visual->strikeTime < 0 && visual->hp > 0 && !isWalking ) {
                visual->frames = &images.wince;
                visual->frameTime = 0;
                visual->frameDuration = std::clamp( 200.0 / static_cast<double>( images.wince.size() ), 20.0, 70.0 );
            }

            const int32_t count = event.flag ? 12 : 6;
            if ( event.element == Element::PHYSICAL ) {
                bleed( *visual, visual->blowX, visual->blowY, 5 + 3 * std::min( event.value, 7 ) + ( event.flag ? 8 : 0 ), power );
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
                // A quick jump aside.
                const Pos blow = event.to - blowFrom;
                const bool isVertical = std::abs( blow.y ) > std::abs( blow.x );
                visual->shiftSpeedX = isVertical ? 640.0F : ( blow.x >= 0 ? 520.0F : -520.0F );
                visual->shiftSpeedY = isVertical ? 0.0F : -260.0F;
                visual->leanSpeed += visual->shiftSpeedX * 0.008F;
                addLabel( x, y - 50, _( "Miss" ), makeColor( 190, 200, 220 ), false );
            }
            break;
        case EventType::DEATH:
        case EventType::HERO_DIED: {
            if ( visual == nullptr ) {
                break;
            }

            visual->hp = 0;
            if ( event.from != event.to && getRange( event.from, event.to ) < 9 ) {
                const float dx = x - getCenterX( event.from );
                const float dy = y - getCenterY( event.from );
                const float length = std::max( std::hypot( dx, dy ), 1.0F );
                visual->blowX = dx / length;
                visual->blowY = dy / length;
            }
            visual->blowElement = event.type == EventType::DEATH ? event.element : visual->blowElement;
            startDeath( *visual );

            if ( !isSeen ) {
                break;
            }
            if ( event.from != event.to && event.type == EventType::DEATH ) {
                freeze( visual->actor.isElite || visual->actor.isBoss ? 70 : 52 );
            }

            addParticles( x, y + 8, 4, 8, 70, makeColor( 150, 142, 130 ), makeColor( 60, 56, 54 ), 0.5F, ParticleKind::DUST, 60, 2 );

            if ( event.type == EventType::HERO_DIED ) {
                shakePower = 9;
                hurtPower = 1.6F;
                startMoment( *visual, 2600 );
                addParticles( flameX, flameY, 30, 26, 90, makeColor( 255, 220, 120 ), makeColor( 200, 50, 10 ), 0.8F, ParticleKind::SPARK, 90, 2 );
            }
            else if ( visual->actor.isBoss ) {
                shakePower = 14;
                startMoment( *visual, 1900 );
                flashes.push_back( { x, y, 260, { 1.2F, 1.0F, 0.6F }, 0, 300 } );
                waves.push_back( { x, y, 260, makeColor( 255, 230, 160 ), 0, 650 } );
                addParticles( x, y, 30, 130, 320, makeColor( 255, 240, 170 ), makeColor( 220, 70, 20 ), 1.2F, ParticleKind::SPARK, 120, 2 );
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
            blastX = x;
            blastY = y;
            blastTime = time;
            const float radius = std::max( static_cast<float>( event.value ), 1.0F );
            const bool isBig = event.tiles.size() > 9;
            addExplosion( x, y, radius, event.element );

            const Rgb light
                = Rgb{ static_cast<float>( getRed( color ) ), static_cast<float>( getGreen( color ) ), static_cast<float>( getBlue( color ) ) } * ( 1.7F / 255.0F );
            flashes.push_back( { x, y, 190 + radius * 50, light, 0, 330 } );
            waves.push_back( { x, y, ( radius + 0.7F ) * static_cast<float>( tileSize ), color, 0, 230 } );
            addParticles( x, y, 10, isBig ? 60 : 36, 260, addLight( color, makeColor( 90, 90, 90 ), 256 ), darken( color, 90 ), 0.6F, ParticleKind::SPARK, 260, 2 );
            addParticles( x, y, 6, 14, 140, makeColor( 120, 112, 106 ), makeColor( 40, 38, 38 ), 0.8F, ParticleKind::DUST, 60, 2 );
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
                                coverByShadow( decals.at( pos.x * tileSize + px, pos.y * tileSize + py ),
                                               static_cast<uint32_t>( 120 + 120 * std::min( distance, 1.0F ) ) );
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
                trophy = { event.itemId, 0, 1150 };
                Visual * hero = getVisual( heroId );
                if ( hero != nullptr ) {
                    hero->squashSpeed -= 3.2F;
                }
                waves.push_back( { x, y, 110, sparkle, 0, 420 } );
                flashes.push_back( { x, y, 260, { 1.5F, 1.2F, 0.6F }, 0, 700 } );
            }
            break;
        }
        case EventType::ITEM_POWER: {
            const Visual * hero = getVisual( heroId );
            const bool isOnHero = hero != nullptr && std::hypot( hero->x - x, hero->y - y ) < static_cast<float>( tileSize ) * 0.6F;
            if ( isSeen || isOnHero || event.from == world.hero.pos ) {
                const float dx = static_cast<float>( event.to.x - event.from.x );
                const float dy = static_cast<float>( event.to.y - event.from.y );
                const float length = std::max( std::hypot( dx, dy ), 1.0F );
                powerEffects.add( event.itemId, isOnHero, x, y, dx / length, dy / length, event.flag, length );
            }
            break;
        }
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
            if ( event.flag ) {
                // Only a piece of the floor.
                addParticles( x, y, 2, 18, 80, toColor( getLook().floor.bright ), toColor( getLook().floor.dark ), 0.5F, ParticleKind::DUST, 420, 4 );
                break;
            }
            addParticles( x, y, 20, 40, 190, toColor( getLook().wall.bright ), toColor( getLook().wall.dark ), 0.8F, ParticleKind::DUST, 420, 4 );
            shakePower = std::max( shakePower, 7.0 );
            break;
        }
        case EventType::FLOATING_TEXT:
            addLabel( x, y - 46, _( event.text ), makeColor( 255, 236, 170 ), false );
            break;
        case EventType::ABILITY:
            isAbilityShown = true;
            if ( visual != nullptr ) {
                showAbility( *visual );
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
        case EventType::NEW_FLOOR: {
            // The hero jumps down from the previous floor.
            Visual * hero = getVisual( heroId );
            if ( hero != nullptr && !isSkipping ) {
                hero->dropTime = 0;
            }
            break;
        }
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
                impact = std::max( impact, strikeDuration );
                break;
            case EventType::PROJECTILE:
                playEvent( event );
                if ( !flights.empty() ) {
                    impact = std::max( impact, ( flights.back().duration - flights.back().time ) / timeScale );
                }
                break;
            case EventType::MOVE:
                playEvent( event );
                if ( event.value == 1 && isAbilityShown && event.actorId == heroId && world.heroType == HeroType::VAMPIRE ) {
                    // The bat bites on its way.
                    impact = std::max( impact, 55.0 );
                }
                if ( event.value == 0 && event.actorId == heroId && isHeroFree ) {
                    // He is already there.
                    break;
                }
                tail = std::max( tail, event.value == 0 ? 30.0 : ( event.value == 1 ? getDashDuration( event ) - strikeDuration : 60.0 ) );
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

    bool View::Data::isHeroWalking() const
    {
        if ( isHeroFree ) {
            return std::hypot( heroSpeedX, heroSpeedY ) > 0.05F;
        }
        const Visual * hero = getVisual( heroId );
        return hero != nullptr && !hero->path.empty() && hero->path.front().kind == 0;
    }

    void View::Data::stopHeroMotion()
    {
        Visual * hero = getVisual( heroId );
        if ( isHeroFree && hero != nullptr ) {
            hero->isStriding = false;
            hero->toX = hero->x;
            hero->toY = hero->y;
        }
        isHeroFree = false;
        heroSpeedX = 0;
        heroSpeedY = 0;
    }

    // The place is already known, only legs and the body have to follow it.
    void View::Data::moveFreeHero( Visual & visual, const double deltaTime )
    {
        constexpr float usualSpeed{ static_cast<float>( tileSize / stepDuration ) };
        constexpr float length{ static_cast<float>( tileSize ) };
        const float passed = static_cast<float>( deltaTime );
        const float speed = std::hypot( heroSpeedX, heroSpeedY );

        // Speeds are smaller than this only for a moment before a stop.
        constexpr float walkingSpeed{ 0.11F };
        if ( speed > walkingSpeed ) {
            visual.slowTime = 0;
            if ( !visual.isStriding ) {
                visual.isStriding = true;
                // Every walk begins with another leg.
                visual.walked = std::round( visual.walked / length ) * length;
            }
            const float before = std::floor( visual.walked / length );
            visual.walked += speed * passed;
            if ( std::floor( visual.walked / length ) > before ) {
                makeFootstep( visual );
            }
        }
        else if ( visual.isStriding ) {
            // The hero stops with both legs on the floor, wherever it happens.
            const float target = std::round( visual.walked / length ) * length;
            const float step = 0.20F * passed;
            visual.slowTime += deltaTime;
            if ( std::fabs( target - visual.walked ) <= step ) {
                visual.walked = target;
                // The speed is zero for a moment when he turns back. It is not a stop.
                if ( visual.slowTime > 70 ) {
                    visual.isStriding = false;
                    land( visual );
                }
            }
            else {
                visual.walked += target > visual.walked ? step : -step;
            }
        }

        if ( visual.isStriding ) {
            visual.restTime = 0;
            // Walking interrupts gestures.
            if ( visual.strikeTime < 0 ) {
                visual.frames = nullptr;
            }
        }
        else {
            visual.restTime += deltaTime;
        }

        // Small speeds mean that he is pushed or slides.
        if ( std::fabs( heroSpeedX ) > 0.15F && visual.strikeTime < 0 ) {
            visual.isLookingLeft = heroSpeedX < 0;
        }
        swingVisual( visual, deltaTime, heroSpeedX / usualSpeed, heroSpeedY / usualSpeed );
    }

    // Every enemy has its own pace.
    double View::Data::getStepDuration( const Visual & visual ) const
    {
        const Actor * actor = world.getActorById( visual.actor.id );
        const int32_t length = actor == nullptr ? visual.actor.stepLength : actor->stepLength;
        return length > 0 ? turnDuration * length / clockGroupCount : turnDuration;
    }

    void View::Data::moveVisual( Visual & visual, const double deltaTime )
    {
        if ( isHeroFree && visual.actor.id == heroId ) {
            moveFreeHero( visual, deltaTime );
            return;
        }

        const float oldX = visual.x;
        const float oldY = visual.y;
        const bool isStepping = !visual.path.empty() && visual.path.front().kind == 0;

        if ( visual.path.empty() ) {
            visual.speed = 0;
            visual.restTime += deltaTime;
            swingVisual( visual, deltaTime, 0, 0 );
            return;
        }
        visual.restTime = 0;

        // While the hero walks there is a turn for every tile of his way, so others go with the same speed and never stop between turns.
        const bool hasOwnClock = turnDuration > 0 && visual.actor.id != heroId;
        const bool isChasing = hasOwnClock || ( isHeroFree && isHeroWalking() );
        // With their own clock enemies go all the time and do not jump from tile to tile.
        const float usualSpeed
            = static_cast<float>( tileSize / ( hasOwnClock ? getStepDuration( visual ) * 0.97 : ( isHeroFree ? carefulStepDuration : stepDuration ) ) );
        // The creature starts to slow down here. If the next step begins before this moment then the speed never changes.
        const float brakeDistance = isChasing ? 3.0F : 9.0F;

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
                // Every tile is exactly one step, a diagonal one too.
                visual.walked = std::round( ( visual.walked + distance ) / static_cast<float>( tileSize ) ) * static_cast<float>( tileSize );
                visual.path.erase( visual.path.begin() );

                if ( visual.path.empty() ) {
                    visual.speed = 0;
                    land( visual );
                }
                else if ( point.kind == 0 ) {
                    makeFootstep( visual );
                }
            }
            else {
                visual.x += dx / distance * step;
                visual.y += dy / distance * step;
                visual.walked += point.kind == 0 && point.length > static_cast<float>( tileSize ) ? step * static_cast<float>( tileSize ) / point.length : step;

                visual.echoWay += point.kind == 1 ? step : 0.0F;
                if ( visual.echoWay > 24 ) {
                    visual.echoWay -= 24;
                    addEcho( visual, getEchoColor( visual ), 170 );
                    if ( !visual.actor.isFlying && !getCreatureImages( visual.actor.monsterId ).isShapeshifter ) {
                        addParticles( visual.x, visual.y + 13, 0, 3, 40, makeColor( 160, 148, 134 ), makeColor( 74, 68, 62 ), 0.40F, ParticleKind::DUST, 30, 3 );
                    }
                }
            }
        }

        if ( isStepping && deltaTime > 0 ) {
            const float fullSpeed = usualSpeed * static_cast<float>( deltaTime );
            swingVisual( visual, deltaTime, ( visual.x - oldX ) / fullSpeed, ( visual.y - oldY ) / fullSpeed );
        }
        else {
            swingVisual( visual, deltaTime, 0, 0 );
        }
    }

    // The body does not follow legs at once: it leans forward when the creature runs and swings when it stops. The speed is 1 for a usual step.
    void View::Data::swingVisual( Visual & visual, const double deltaTime, const float speedX, const float speedY )
    {
        const CreatureImages & images = getCreatureImages( visual.actor.monsterId );

        // Big creatures are heavy and animals run with their whole body.
        const float power = images.isWide ? 0.05F : std::clamp( 0.17F - static_cast<float>( images.height ) * 0.0009F, 0.06F, 0.13F );
        const float targetLean = std::clamp( speedX, -1.5F, 1.5F ) * power;
        const float targetMotion = std::min( std::hypot( speedX, speedY ), 1.0F );

        double timeLeft = std::min( deltaTime, 200.0 );
        while ( timeLeft > 0 ) {
            const float part = static_cast<float>( std::min( timeLeft, 2.0 ) ) / 1000;
            timeLeft -= 2.0;

            // A spring which makes about 3 swings per second.
            visual.leanSpeed += ( ( targetLean - visual.lean ) * 480.0F - visual.leanSpeed * 20.0F ) * part;
            visual.lean += visual.leanSpeed * part;
            // The same for the consequences of blows.
            visual.shiftSpeedX += ( -visual.shiftX * 480.0F - visual.shiftSpeedX * 26.0F ) * part;
            visual.shiftX += visual.shiftSpeedX * part;
            visual.shiftSpeedY += ( -visual.shiftY * 480.0F - visual.shiftSpeedY * 26.0F ) * part;
            visual.shiftY += visual.shiftSpeedY * part;
            visual.squashSpeed += ( -visual.squash * 800.0F - visual.squashSpeed * 24.0F ) * part;
            visual.squash += visual.squashSpeed * part;
            visual.motion += ( targetMotion - visual.motion ) * std::min( part * ( targetMotion > visual.motion ? 30.0F : 11.0F ), 1.0F );
        }

        const float direction = visual.isLookingLeft ? -1.0F : 1.0F;
        if ( !visual.isTurnReady ) {
            // It has just appeared.
            visual.isTurnReady = true;
            visual.turn = direction;
        }
        const float turnStep = static_cast<float>( deltaTime / 40 );
        visual.turn = direction > 0 ? std::min( visual.turn + turnStep, 1.0F ) : std::max( visual.turn - turnStep, -1.0F );
    }

    // The rest of the movement belongs to springs, so nothing jumps.
    void View::Data::stopStrike( Visual & visual )
    {
        const auto [swing, press] = getSwing( visual );
        const float distance = swing * std::fabs( visual.strikePower );
        visual.shiftX += visual.strikeX * distance + visual.strikeSide * std::max( swing, 0.0F );
        visual.shiftY += visual.strikeY * distance;
        visual.lean += visual.strikeX * swing * ( getCreatureImages( visual.actor.monsterId ).isWide ? 0.05F : 0.17F );
        visual.squash += press;
        visual.strikeTime = -1;
        visual.windup = 0;
    }

    void View::Data::updateWindup( Visual & visual, const double deltaTime )
    {
        const Intent & intent = visual.actor.intent;
        const bool isReady = isSynchronized && visual.actor.id != heroId && ( intent.type == IntentType::ATTACK || intent.type == IntentType::AIM )
                             && !intent.tiles.empty() && World::isHostile( visual.actor ) && !visual.actor.has( Status::STUN ) && !visual.actor.has( Status::FROZEN )
                             && visual.path.empty() && visual.frames == nullptr && visual.strikeTime < 0;
        if ( !isReady ) {
            if ( isSynchronized || visual.strikeTime >= 0 ) {
                visual.windup = std::max( visual.windup - static_cast<float>( deltaTime / 120 ), 0.0F );
            }
            return;
        }

        if ( visual.windup <= 0 ) {
            // Several tiles can be in danger, the hero is the most important target.
            const auto target = std::find( intent.tiles.begin(), intent.tiles.end(), world.hero.pos );
            const Pos tile = target != intent.tiles.end() ? *target : intent.tiles.front();
            const float dx = getCenterX( tile ) - visual.toX;
            const float dy = getCenterY( tile ) - visual.toY;
            const float length = std::max( std::hypot( dx, dy ), 1.0F );
            const size_t direction = std::fabs( dy ) > std::fabs( dx ) * 1.2F ? ( dy < 0 ? 0 : 2 ) : 1;

            const CreatureImages & images = getCreatureImages( visual.actor.monsterId );
            const bool isShooting = !images.shooting[direction].empty() && getRange( intent.tiles.back(), visual.actor.pos ) > 1;
            const std::vector<int32_t> & frames = isShooting ? images.shooting[direction] : images.melee[direction];
            visual.windupFrames = frames.empty() ? nullptr : &frames;
            visual.windupFrame = isShooting ? images.shootingWindup[direction] : images.meleeWindup[direction];
            visual.strikeX = dx / length;
            visual.strikeY = dy / length;
            visual.strikePower = 16;
        }
        visual.windup = std::min( visual.windup + static_cast<float>( deltaTime / 230 ), 1.0F );
    }

    void View::Data::startStrike( Visual & visual, const Event & event )
    {
        const float dx = getCenterX( event.to ) - visual.toX;
        const float dy = getCenterY( event.to ) - visual.toY;
        const float length = std::max( std::hypot( dx, dy ), 1.0F );
        const CreatureImages & images = getCreatureImages( visual.actor.monsterId );
        const size_t direction = std::fabs( dy ) > std::fabs( dx ) * 1.2F ? ( dy < 0 ? 0 : 2 ) : 1;

        // The hero does not always stand in the middle of his tile, but he must not turn around because of that.
        if ( std::fabs( dx ) > std::max( std::fabs( dy ) * 0.6F, 1.0F ) ) {
            visual.isLookingLeft = dx < 0;
        }

        // Enemies do not tell that they are shooting, but there is always a projectile in the same step.
        bool isShooting = event.flag;
        for ( size_t i = queuePosition; event.actorId != heroId && i < queue.size() && queue[i].step == event.step; ++i ) {
            isShooting = isShooting || ( queue[i].type == EventType::PROJECTILE && queue[i].actorId == event.actorId );
        }

        const bool hasShootingFrames = isShooting && !images.shooting[direction].empty();
        const std::vector<int32_t> & frames = hasShootingFrames ? images.shooting[direction] : images.melee[direction];
        if ( !frames.empty() ) {
            visual.frames = &frames;
            visual.frameTime = 0;
            visual.strikeContact
                = std::min( hasShootingFrames ? images.shootingContact[direction] : images.meleeContact[direction], static_cast<int32_t>( frames.size() ) );
        }

        // The attack begins from the pose where the enemy has been waiting.
        const float readiness = visual.strikeTime < 0 ? visual.windup : 0;
        if ( readiness <= 0 ) {
            stopStrike( visual );
        }
        visual.strikeSwing = readiness;
        visual.strikeFirst = readiness > 0.5F && visual.windupFrames == &frames ? visual.windupFrame : 0;
        visual.windup = 0;

        visual.strikeX = dx / length;
        visual.strikeY = dy / length;
        visual.strikePower = -7.0F;
        visual.strikeSide = 0;
        // The effect meets the weapon on its way to the middle of the target.
        float weaponX = 0;
        if ( !isShooting && direction != 1 ) {
            const float side = static_cast<float>( visual.isLookingLeft ? -images.weaponSide[direction] : images.weaponSide[direction] );
            visual.strikeSide = -std::clamp( side * 0.72F, -26.0F, 26.0F );
            weaponX = std::clamp( side + visual.strikeSide, -13.0F, 13.0F );
        }
        if ( !isShooting ) {
            // Those who have long arms and weapons do not have to jump.
            visual.strikePower = direction == 1 ? std::clamp( length * 0.96F - static_cast<float>( images.weaponReach ), 4.0F, 22.0F ) : 18.0F;
        }
        visual.strikeImpact = strikeDuration * timeScale;
        visual.strikeTime = 0;

        const Pos place{ static_cast<int32_t>( visual.toX ) / tileSize, static_cast<int32_t>( visual.toY ) / tileSize };
        if ( isShooting || !isVisible( place ) ) {
            return;
        }

        Slash slash;
        slash.kind = getSlashKind( visual.actor.monsterId );
        slash.fromX = visual.toX + weaponX;
        slash.fromY = visual.toY + 15 - std::clamp( static_cast<float>( images.height ) * 0.55F, 22.0F, 60.0F );
        // The target is pushed back at the same moment.
        const float distance = static_cast<float>( tileSize ) + 9;
        slash.toX = visual.toX + dx / length * distance + weaponX;
        slash.toY = visual.toY + dy / length * distance - 16;
        slash.size = std::clamp( 13.0F + static_cast<float>( images.height ) * 0.17F, 18.0F, 34.0F );
        slash.color = event.element == Element::PHYSICAL ? makeColor( 214, 224, 240 ) : getElementColor( event.element );
        if ( event.actorId == heroId ) {
            switch ( world.heroType ) {
            case HeroType::PIKEMAN:
                slash.color = event.element == Element::PHYSICAL ? makeColor( 255, 224, 150 ) : slash.color;
                break;
            case HeroType::VAMPIRE:
                slash.color = event.element == Element::PHYSICAL ? makeColor( 255, 60, 60 ) : slash.color;
                break;
            case HeroType::ROGUE:
                slash.color = event.element == Element::PHYSICAL ? makeColor( 214, 170, 255 ) : slash.color;
                break;
            default:
                break;
            }
            if ( slash.kind == SlashKind::THRUST ) {
                // The long pike.
                const float reach = static_cast<float>( tileSize ) * ( 0.62F + 0.75F * static_cast<float>( std::max( world.stats.reach, 1 ) - 1 ) );
                slash.toX += dx / length * reach;
                slash.toY += dy / length * reach;
            }
        }
        else if ( event.element == Element::PHYSICAL ) {
            slash.color = makeColor( 255, 190, 170 );
        }
        slash.time = isSkipping ? 0.0 : -visual.strikeImpact * 0.62;
        slash.duration = visual.actor.isBoss ? 210 : ( slash.kind == SlashKind::BITE ? 125 : 150 );
        slash.isMirrored = effectRandom.getInt( 0, 1 ) == 0;
        slashes.push_back( slash );
    }

    void View::Data::startMoment( const Visual & visual, const double duration )
    {
        deathMoment.isHero = visual.actor.id == heroId;
        deathMoment.isSlow = !isSkipping || deathMoment.isHero;
        deathMoment.x = visual.x;
        deathMoment.y = visual.y;
        deathMoment.time = 0;
        deathMoment.duration = duration;
        deathMoment.burstCount = 0;

        Music::Stop();
        silenceTime = deathMoment.isHero ? -1 : 2300;
    }

    double View::Data::getMomentSpeed() const
    {
        if ( deathMoment.duration <= 0 || !deathMoment.isSlow ) {
            return 1;
        }

        // The last blow is seen like on a picture, then everything falls slowly.
        const double pause = deathMoment.isHero ? 190 : 140;
        const double slowEnd = deathMoment.isHero ? 900 : 750;
        constexpr double slowSpeed{ 0.24 };
        constexpr double returnDuration{ 450 };
        if ( deathMoment.time < pause ) {
            return 0;
        }
        return slowSpeed + ( 1 - slowSpeed ) * std::clamp( ( deathMoment.time - slowEnd ) / returnDuration, 0.0, 1.0 );
    }

    float View::Data::getMomentLight( const float x, const float y ) const
    {
        if ( deathMoment.duration <= 0 ) {
            return 1;
        }

        double power = std::min( deathMoment.time / 160, 1.0 );
        double center = 1;
        if ( deathMoment.isHero ) {
            // The light goes out at the end.
            center = 1 - 0.94 * std::clamp( ( deathMoment.time - 1450 ) / 650, 0.0, 1.0 );
        }
        else {
            power *= std::clamp( ( deathMoment.duration - deathMoment.time ) / 650, 0.0, 1.0 );
        }

        constexpr float radius{ 88 };
        const float dx = x - deathMoment.x;
        const float dy = y - deathMoment.y;
        const float squared = ( dx * dx + dy * dy ) / ( radius * radius );
        const float darkness = deathMoment.isHero ? 0.06F : 0.16F;
        const float spot = darkness + ( static_cast<float>( center ) - darkness ) / ( 1 + squared * squared );
        return 1 - static_cast<float>( power ) * ( 1 - std::max( spot, 0.04F ) );
    }

    void View::Data::applyMomentLight()
    {
        if ( deathMoment.duration <= 0 ) {
            return;
        }

        const float firstX = static_cast<float>( ( left >> lightShift ) * lightStep );
        const float firstY = static_cast<float>( ( top >> lightShift ) * lightStep );
        size_t node = 0;
        for ( int32_t j = 0; j < nodeRows; ++j ) {
            for ( int32_t i = 0; i < nodeColumns; ++i, ++node ) {
                const float light = getMomentLight( firstX + static_cast<float>( i * lightStep ), firstY + static_cast<float>( j * lightStep ) );
                lightRed[node] *= light;
                lightGreen[node] *= light;
                lightBlue[node] *= light;
            }
        }
    }

    void View::Data::updateMoment( const double deltaTime )
    {
        if ( silenceTime >= 0 ) {
            silenceTime -= deltaTime;
            if ( silenceTime < 0 && world.state == RunState::PLAYING ) {
                playFloorMusic( world );
            }
        }

        if ( trophy.itemId > 0 ) {
            trophy.time += deltaTime;
            if ( trophy.time >= trophy.duration ) {
                trophy = {};
            }
        }

        if ( deathMoment.duration <= 0 ) {
            return;
        }
        deathMoment.time += deltaTime;
        if ( deathMoment.time >= deathMoment.duration && !deathMoment.isHero ) {
            deathMoment = {};
            return;
        }

        // A boss is torn apart by several flashes, the last one is the strongest.
        constexpr int32_t maxBursts{ 5 };
        while ( !deathMoment.isHero && deathMoment.burstCount < maxBursts && deathMoment.time > 260 + 210 * deathMoment.burstCount ) {
            ++deathMoment.burstCount;
            const bool isLast = deathMoment.burstCount == maxBursts;
            const float x = deathMoment.x + ( isLast ? 0.0F : effectRandom.get( -34.0F, 34.0F ) );
            const float y = deathMoment.y - ( isLast ? 12.0F : effectRandom.get( -6.0F, 52.0F ) );
            flashes.push_back( { x, y, isLast ? 620.0F : 210.0F, { 1.9F, 1.5F, 0.9F }, 0, isLast ? 700.0 : 260.0 } );
            addParticles( x, y + 14, 14, isLast ? 120 : 26, isLast ? 340.0F : 190.0F, makeColor( 255, 240, 170 ), makeColor( 220, 70, 20 ), isLast ? 1.1F : 0.6F,
                          ParticleKind::SPARK, 120, 2 );
            if ( isLast ) {
                waves.push_back( { x, y, 300, makeColor( 255, 230, 160 ), 0, 620 } );
            }
            const int32_t puffCount = isLast ? 14 : 4;
            const float puffPower = isLast ? 1.0F : 0.5F;
            for ( int32_t i = 0; i < puffCount; ++i ) {
                const float angle = effectRandom.get( 0.0F, 6.283F );
                Puff puff;
                puff.x = x + std::cos( angle ) * effectRandom.get( 0.0F, 34.0F ) * puffPower;
                puff.y = y + std::sin( angle ) * effectRandom.get( 0.0F, 26.0F ) * puffPower;
                puff.speedX = std::cos( angle ) * 120 * puffPower;
                puff.speedY = std::sin( angle ) * 80 * puffPower - 20;
                puff.radius = effectRandom.get( 9.0F, 20.0F ) * puffPower;
                puff.duration = static_cast<double>( effectRandom.get( 240.0F, 460.0F ) );
                puff.seed = effectRandom.getInt( 0, 10000 );
                puffs.push_back( puff );
            }
            shakePower = std::max( shakePower, isLast ? 15.0 : 6.0 );
        }
    }

    void View::Data::drawTrophy()
    {
        const Visual * hero = getVisual( heroId );
        if ( trophy.itemId <= 0 || hero == nullptr || hero->deathTime >= 0 ) {
            return;
        }

        const ItemInfo & item = getItem( trophy.itemId );
        const uint32_t mapImage = static_cast<uint32_t>( std::max( item.artifactId - 1, 0 ) * 2 + 1 );
        const bool isOnMap = item.artifactId > 4 && mapImage < 163 && Assets::getImage( ICN::OBJNARTI, mapImage ).width() > 4;
        const fheroes2::Sprite & sprite
            = isOnMap ? Assets::getImage( ICN::OBJNARTI, mapImage ) : Assets::getImage( ICN::ARTFX, static_cast<uint32_t>( std::max( item.artifactId - 1, 0 ) ) );

        // It jumps up like on a spring, stays there and then goes to the hero.
        const float progress = static_cast<float>( trophy.time );
        const float rise = 1 - std::exp( -progress / 75 ) * std::cos( progress / 62 );
        const float end = std::clamp( ( progress - static_cast<float>( trophy.duration ) + 200 ) / 200, 0.0F, 1.0F );
        const float size = std::max( ( 0.35F + 0.85F * rise ) * ( 1 - end * end ), 0.05F );
        const float bodyHeight = static_cast<float>( std::min( getCreatureImages( hero->actor.monsterId ).height, 90 ) );
        // The hero holds it in front of him. The announcement of the artifact is above.
        const float side = ( hero->isLookingLeft ? -1.0F : 1.0F ) * ( 12 + 14 * rise ) * ( 1 - end );
        const float x = hero->x + side;
        const float y = hero->y + 6 - bodyHeight * 0.50F * rise * ( 1 - end * 0.4F );

        const Color color = getRarityColor( item.rarity );
        const float rayLength = 34 * std::min( rise, 1.1F ) * ( 1 - end );
        constexpr int32_t rayCount{ 9 };
        for ( int32_t i = 0; i < rayCount; ++i ) {
            const float angle = progress * 0.0011F + static_cast<float>( i ) * static_cast<float>( pi ) * 2 / rayCount;
            const float cosine = std::cos( angle );
            const float sine = std::sin( angle );
            const float length = rayLength * ( i % 2 == 0 ? 1.0F : 0.72F );
            for ( float distance = 9; distance < length; distance += 2 ) {
                const uint32_t alpha = static_cast<uint32_t>( 190 * ( 1 - distance / length ) );
                const int32_t raySize = 2 + static_cast<int32_t>( distance / 12 );
                const float half = static_cast<float>( raySize ) / 2;
                drawBlock( static_cast<double>( x + cosine * distance - half ), static_cast<double>( y + sine * distance - half ), raySize, raySize, color, alpha );
            }
        }

        SpriteStyle style;
        style.scaleX = size;
        style.scaleY = size;
        style.minLight = 1;
        style.lightY = -1;
        style.outline = color;
        style.outlinePower = 256;
        if ( progress < 130 ) {
            style.flash = makeColor( 255, 255, 255 );
            style.flashPower = static_cast<uint32_t>( 230 * ( 1 - progress / 130 ) );
        }
        drawSprite( sprite, static_cast<double>( x - static_cast<float>( sprite.width() ) * size / 2 ),
                    static_cast<double>( y - static_cast<float>( sprite.height() ) * size / 2 ), style );
    }

    void View::Data::updateStrike( Visual & visual, const double deltaTime )
    {
        if ( visual.strikeTime < 0 ) {
            return;
        }

        const bool isBefore = visual.strikeTime < visual.strikeImpact;
        visual.strikeTime += deltaTime;
        if ( isBefore && visual.strikeTime >= visual.strikeImpact ) {
            // The blow is over, the rest of the movement belongs to springs.
            const CreatureImages & images = getCreatureImages( visual.actor.monsterId );
            const float distance = std::fabs( visual.strikePower );
            visual.shiftX += visual.strikeX * distance + visual.strikeSide;
            visual.shiftY += visual.strikeY * distance;
            visual.shiftSpeedX += visual.strikeX * visual.strikePower * 13.0F;
            visual.shiftSpeedY += visual.strikeY * visual.strikePower * 13.0F;
            if ( visual.strikePower < 0 ) {
                // The shot throws the shooter back.
                visual.shiftX -= visual.strikeX * distance;
                visual.shiftY -= visual.strikeY * distance;
                visual.shiftSpeedX *= 2.2F;
                visual.shiftSpeedY *= 2.2F;
                visual.leanSpeed -= visual.strikeX * 3.4F;
            }
            visual.lean += visual.strikeX * ( images.isWide ? 0.05F : 0.17F );
            visual.squash += -0.06F;
        }

        if ( visual.strikeTime > visual.strikeImpact + 245 ) {
            visual.strikeTime = -1;
            const std::vector<int32_t> * frames = visual.frames;
            const CreatureImages & images = getCreatureImages( visual.actor.monsterId );
            const auto isSame = [frames]( const std::vector<int32_t> & other ) { return &other == frames; };
            if ( std::any_of( images.melee.begin(), images.melee.end(), isSame ) || std::any_of( images.shooting.begin(), images.shooting.end(), isSame ) ) {
                visual.frames = nullptr;
            }
        }
    }

    // The direction has the length of 1. The usual power is also 1.
    void View::Data::takeBlow( Visual & visual, const float directionX, const float directionY, const float power )
    {
        const CreatureImages & images = getCreatureImages( visual.actor.monsterId );
        const float weight = ( visual.actor.isHeavy || visual.actor.isBoss ? 0.55F : 1.0F ) * power * ( images.isWide ? 0.8F : 1.0F );

        visual.shiftSpeedX = std::clamp( visual.shiftSpeedX + directionX * weight * 500.0F, -1000.0F, 1000.0F );
        visual.shiftSpeedY = std::clamp( visual.shiftSpeedY + directionY * weight * 420.0F, -900.0F, 900.0F );
        visual.leanSpeed = std::clamp( visual.leanSpeed + directionX * weight * ( images.isWide ? 2.4F : 6.0F ), -11.0F, 11.0F );
        // It is pressed in the direction of the blow at first and then swings back.
        visual.squashSpeed = std::clamp( ( std::fabs( directionY ) - std::fabs( directionX ) ) * weight * 5.0F, -8.0F, 8.0F );
    }

    Color View::Data::getEchoColor( const Visual & visual ) const
    {
        if ( visual.actor.id != heroId ) {
            return makeColor( 150, 60, 50 );
        }
        switch ( world.heroType ) {
        case HeroType::PIKEMAN:
            return makeColor( 255, 206, 110 );
        case HeroType::VAMPIRE:
            return makeColor( 170, 20, 40 );
        case HeroType::ROGUE:
            return makeColor( 120, 84, 170 );
        case HeroType::MAGE:
            return makeColor( 255, 150, 50 );
        case HeroType::ELF:
            return makeColor( 140, 230, 120 );
        default:
            return makeColor( 170, 200, 255 );
        }
    }

    void View::Data::addEcho( const Visual & visual, const Color color, const double duration )
    {
        const Pos place{ static_cast<int32_t>( visual.x ) / tileSize, static_cast<int32_t>( visual.y ) / tileSize };
        Echo echo;
        if ( echoes.size() > 40 || !isVisible( place ) || !getPose( visual, echo.pose ) ) {
            return;
        }

        SpriteStyle & style = echo.pose.style;
        style.body = nullptr;
        style.tint = color;
        style.tintPower = 200;
        style.flashPower = 0;
        style.outlinePower = 0;
        style.lightY = -1;
        echo.duration = duration;
        echoes.push_back( std::move( echo ) );
    }

    void View::Data::addSmoke( const float x, const float y, const int32_t count, const float power )
    {
        for ( int32_t i = 0; i < count; ++i ) {
            const float angle = effectRandom.get( 0.0F, 6.283F );
            const float distance = effectRandom.get( 0.2F, 1.0F ) * 22 * power;

            Puff puff;
            puff.x = x + std::cos( angle ) * distance * 0.5F;
            puff.y = y + 4 - effectRandom.get( 0.0F, 34.0F ) + std::sin( angle ) * distance * 0.3F;
            puff.speedX = std::cos( angle ) * 90 * power;
            puff.speedY = std::sin( angle ) * 50 * power - 30;
            puff.radius = effectRandom.get( 7.0F, 15.0F ) * power;
            puff.duration = static_cast<double>( effectRandom.get( 220.0F, 430.0F ) );
            puff.seed = effectRandom.getInt( 0, 10000 );
            puff.isSmoke = true;
            puffs.push_back( puff );
        }
    }

    // Every hero has his own ability and it has to be recognized at once.
    void View::Data::showAbility( Visual & visual )
    {
        const float x = visual.x;
        const float y = visual.y;

        switch ( world.heroType ) {
        case HeroType::PIKEMAN:
            // He pushes off the floor.
            waves.push_back( { x, y + 10, 46, makeColor( 255, 220, 150 ), 0, 200 } );
            flashes.push_back( { x, y, 150, { 0.9F, 0.7F, 0.4F }, 0, 260 } );
            addParticles( x, y + 12, 0, 12, 90, makeColor( 170, 156, 140 ), makeColor( 76, 70, 64 ), 0.5F, ParticleKind::DUST, 40, 3 );
            break;
        case HeroType::WOLF:
            // The voice goes around in rings.
            for ( int32_t i = 0; i < 4; ++i ) {
                waves.push_back( { x, y - 10, 270, i % 2 == 0 ? makeColor( 190, 206, 255 ) : makeColor( 110, 120, 200 ), -90.0 * i, 520 } );
            }
            flashes.push_back( { x, y, 300, { 0.5F, 0.6F, 1.2F }, 0, 620 } );
            visual.squashSpeed = -7.0F;
            shakePower = std::max( shakePower, 4.0 );
            break;
        case HeroType::ELF:
            waves.push_back( { x, y - 8, 64, makeColor( 150, 240, 130 ), 0, 260 } );
            flashes.push_back( { x, y, 170, { 0.6F, 1.0F, 0.5F }, 0, 300 } );
            addParticles( x, y + 4, 18, 26, 150, makeColor( 190, 255, 130 ), makeColor( 40, 120, 40 ), 0.55F, ParticleKind::SPARK, 90, 2 );
            visual.squashSpeed = 5.0F;
            break;
        case HeroType::VAMPIRE:
            flashes.push_back( { x, y, 160, { 1.0F, 0.2F, 0.3F }, 0, 320 } );
            addParticles( x, y + 4, 20, 14, 110, makeColor( 200, 30, 40 ), makeColor( 60, 0, 14 ), 0.5F, ParticleKind::SPARK, 0, 2 );
            break;
        case HeroType::ROGUE:
            flashes.push_back( { x, y, 140, { 0.6F, 0.3F, 0.9F }, 0, 240 } );
            break;
        case HeroType::MAGE:
            waves.push_back( { x, y, 60, makeColor( 255, 170, 70 ), 0, 220 } );
            flashes.push_back( { x, y, 180, { 1.3F, 0.7F, 0.3F }, 0, 300 } );
            break;
        default:
            break;
        }
    }

    // An enemy was hit by the ability.
    void View::Data::showAbilityHit( const Visual & visual, const float directionX, const float directionY )
    {
        const Visual * hero = getVisual( heroId );
        if ( hero == nullptr ) {
            return;
        }

        const float x = visual.x;
        const float y = visual.y;

        Slash slash;
        slash.fromX = x - directionX * static_cast<float>( tileSize );
        slash.fromY = y - directionY * static_cast<float>( tileSize ) - 14;
        slash.toX = x;
        slash.toY = y - 14;
        slash.size = 30;
        slash.duration = 210;

        switch ( world.heroType ) {
        case HeroType::PIKEMAN:
            waves.push_back( { x, y, 92, makeColor( 255, 226, 160 ), 0, 260 } );
            flashes.push_back( { x, y, 190, { 1.3F, 1.0F, 0.6F }, 0, 260 } );
            addParticles( x, y, 20, 26, 230, makeColor( 255, 246, 200 ), makeColor( 230, 130, 40 ), 0.35F, ParticleKind::SPARK, 160, 2 );
            shakePower = std::max( shakePower, 7.0 );
            break;
        case HeroType::VAMPIRE: {
            slash.kind = SlashKind::CLAWS;
            slash.color = makeColor( 255, 40, 50 );
            slashes.push_back( slash );
            // The blood flies after the bat.
            for ( int32_t i = 0; i < 16; ++i ) {
                Particle particle;
                particle.x = x + effectRandom.get( -9.0F, 9.0F );
                particle.y = y + effectRandom.get( -5.0F, 5.0F );
                particle.z = effectRandom.get( 8.0F, 36.0F );
                particle.maxLife = effectRandom.get( 0.25F, 0.5F );
                particle.life = particle.maxLife;
                particle.speedX = ( hero->toX - particle.x ) / particle.maxLife;
                particle.speedY = ( hero->toY - particle.y ) / particle.maxLife;
                particle.speedZ = ( 26 - particle.z ) / particle.maxLife;
                particle.start = makeColor( 255, 50, 50 );
                particle.end = makeColor( 170, 0, 20 );
                particle.size = effectRandom.getInt( 1, 3 );
                particles.push_back( particle );
            }
            break;
        }
        case HeroType::ROGUE:
            // A cross over the victim.
            slash.kind = SlashKind::SWEEP;
            slash.color = makeColor( 206, 150, 255 );
            slash.size = 24;
            slash.fromX = x - directionX * 16;
            slash.fromY = y - directionY * 16 - 16;
            slashes.push_back( slash );
            slash.isMirrored = true;
            slash.time = -40;
            slashes.push_back( slash );
            break;
        default:
            break;
        }
    }

    void View::Data::freeze( const double duration )
    {
        // Walking must always be smooth.
        if ( isSkipping || isHeroWalking() ) {
            return;
        }
        freezeTime = std::max( freezeTime, duration * std::max( timeScale, 0.6 ) );
    }

    void View::Data::makeFootstep( const Visual & visual )
    {
        const Pos pos{ static_cast<int32_t>( visual.x ) / tileSize, static_cast<int32_t>( visual.y ) / tileSize };
        if ( visual.actor.isFlying || visual.actor.isGhost || !isVisible( pos ) ) {
            return;
        }

        const bool isWet = getType( pos ) == TileType::WATER;
        addParticles( visual.x, visual.y + 14, 0, isWet ? 5 : 2, isWet ? 60.0F : 26.0F, isWet ? makeColor( 150, 210, 220 ) : makeColor( 150, 140, 128 ),
                      isWet ? makeColor( 40, 90, 110 ) : makeColor( 70, 66, 60 ), 0.28F, ParticleKind::DUST, isWet ? 300.0F : 20.0F, 2 );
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
        // Nobody looks around in the middle of a fight.
        const bool isDangerNear = std::any_of( visuals.begin(), visuals.end(), [this]( const Visual & visual ) {
            return visual.actor.id != heroId && visual.actor.isAwake && visual.deathTime < 0 && World::isHostile( visual.actor ) && isVisible( visual.actor.pos );
        } );

        for ( Visual & visual : visuals ) {
            const CreatureImages & images = getCreatureImages( visual.actor.monsterId );

            visual.age += deltaTime;
            visual.flashTime = std::max( visual.flashTime - deltaTime, 0.0 );
            visual.shownHp += ( static_cast<float>( visual.hp ) - visual.shownHp ) * std::min( seconds * 9, 1.0F );

            moveVisual( visual, deltaTime );

            updateStrike( visual, deltaTime );
            updateWindup( visual, deltaTime );
            if ( visual.dropTime >= 0 ) {
                visual.dropTime += deltaTime;
                if ( visual.dropTime >= dropDuration ) {
                    visual.dropTime = -1;
                    visual.squashSpeed += 6.5F;
                    shakePower = std::max( shakePower, 5.0 );
                    waves.push_back( { visual.x, visual.y + 8, 58, makeColor( 170, 150, 120 ), 0, 300 } );
                    for ( int32_t i = 0; i < 26; ++i ) {
                        const float angle = static_cast<float>( pi * 2 ) * static_cast<float>( i ) / 26;
                        const float speed = effectRandom.get( 70.0F, 170.0F );
                        Particle particle;
                        particle.x = visual.x + std::cos( angle ) * 9;
                        particle.y = visual.y + 11 + std::sin( angle ) * 4;
                        particle.z = 1;
                        particle.speedX = std::cos( angle ) * speed;
                        particle.speedY = std::sin( angle ) * speed * 0.5F;
                        particle.speedZ = effectRandom.get( 10.0F, 60.0F );
                        particle.gravity = 110;
                        particle.drag = 4.5F;
                        particle.maxLife = effectRandom.get( 0.25F, 0.6F );
                        particle.life = particle.maxLife;
                        particle.start = makeColor( 178, 160, 132 );
                        particle.end = makeColor( 84, 74, 62 );
                        particle.size = i % 3 == 0 ? 3 : 2;
                        particle.kind = ParticleKind::DUST;
                        particles.push_back( particle );
                    }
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
                if ( visual.body != nullptr ) {
                    visual.body->update( deltaTime );
                    releasePixels( visual, visual.body->crumble( static_cast<float>( visual.deathTime / visual.deathDuration ) ), true );
                }
                continue;
            }

            updateBody( visual, deltaTime );

            if ( visual.frames != nullptr ) {
                visual.frameTime += deltaTime;
                if ( visual.strikeTime < 0 && visual.frameTime >= visual.frameDuration * static_cast<double>( visual.frames->size() ) ) {
                    visual.frames = nullptr;
                    visual.gestureDelay = static_cast<double>( effectRandom.get( 1500, 6000 ) );
                }
            }
            else if ( !images.gestures.empty() && !visual.actor.has( Status::FROZEN ) && visual.path.empty() && visual.restTime > 1400 && visual.windup <= 0
                      && ( visual.actor.id != heroId || !isDangerNear ) ) {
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
                if ( visual.actor.id == heroId && !auras.empty() && effectRandom.get( 0, 1 ) < seconds * 14 ) {
                    // Transformed heroes shine with the colors of all their families.
                    const Color aura = auras[static_cast<size_t>( effectRandom.get( 0, static_cast<float>( auras.size() ) - 0.01F ) )];
                    addParticles( visual.x + effectRandom.get( -16, 16 ), visual.y + effectRandom.get( 4, 10 ), effectRandom.get( 0, creatureHeight * 0.5F ), 1, 12,
                                  addLight( aura, makeColor( 60, 60, 60 ), 256 ), darken( aura, 110 ), 0.8F, ParticleKind::SPARK, -80, 2 );
                }
                // Those who are badly wounded leave a trail.
                const float wounds = 1 - static_cast<float>( visual.hp ) / static_cast<float>( std::max( visual.maxHp, 1 ) );
                if ( wounds > 0.45F && isLiquid( getMatter( visual.actor.monsterId ) ) && !visual.actor.has( Status::FROZEN )
                     && effectRandom.get( 0, 1 ) < seconds * ( visual.path.empty() ? 1.6F : 9.0F ) * wounds ) {
                    bleed( visual, 0, 0, 1, 0.12F );
                }
                if ( visual.actor.isElite && effectRandom.get( 0, 1 ) < seconds * 10 ) {
                    addParticles( visual.x + effectRandom.get( -14, 14 ), visual.y + 8, 2, 1, 14, makeColor( 255, 214, 110 ), makeColor( 170, 60, 20 ), 0.7F,
                                  ParticleKind::SPARK, -90, 2 );
                }
            }
        }

        visuals.erase( std::remove_if( visuals.begin(), visuals.end(),
                                       []( const Visual & visual ) { return visual.deathTime > visual.deathDuration && visual.actor.id != heroId; } ),
                       visuals.end() );
    }

    // ---------------------------------------------------------------- Pixels of creatures

    int32_t View::Data::getLostTarget( const Visual & visual ) const
    {
        if ( visual.body == nullptr || visual.maxHp <= 0 ) {
            return 0;
        }
        // The hero is always on the screen so he looks better than others.
        const float limit = visual.actor.id == heroId ? 0.28F : ( hasInside( visual.body->getMatterKind() ) ? 0.56F : 0.42F );
        const float lost = 1.0F - static_cast<float>( std::clamp( visual.hp, 0, visual.maxHp ) ) / static_cast<float>( visual.maxHp );
        return static_cast<int32_t>( static_cast<float>( visual.body->getSolidCount() ) * limit * std::pow( lost, 0.85F ) );
    }

    void View::Data::breakBody( Visual & visual )
    {
        const CreatureImages & images = getCreatureImages( visual.actor.monsterId );
        if ( visual.body == nullptr || visual.body->getMonsterId() != visual.actor.monsterId ) {
            visual.body = std::make_shared<Body>( images, visual.actor.monsterId, visual.actor.id * 31 );
        }

        Body & body = *visual.body;
        visual.bodyHp = visual.hp;

        // Even a small wound of a big creature has to be visible, but the body must not disappear before the end.
        const int32_t minimum = visual.actor.id == heroId ? 9 : 14;
        const int32_t limit = body.getSolidCount() * ( visual.actor.id == heroId ? 32 : ( hasInside( body.getMatterKind() ) ? 62 : 48 ) ) / 100;
        const int32_t target = std::min( std::max( getLostTarget( visual ), body.getLostCount() + minimum ), limit );

        const float bodyWidth = static_cast<float>( std::min( images.width, 120 ) );
        const float bodyHeight = static_cast<float>( images.height );
        const bool hasDirection = std::fabs( visual.blowX ) + std::fabs( visual.blowY ) > 0.1F;
        const float side = visual.isLookingLeft ? -1.0F : 1.0F;
        // The hole appears at the side of the attacker.
        const float placeX = -visual.blowX * side * bodyWidth * 0.5F + effectRandom.get( -0.18F, 0.18F ) * bodyWidth;
        const float placeY = bodyHeight * ( -0.50F - 0.20F * std::max( visual.blowY, -0.5F ) + effectRandom.get( -0.16F, 0.16F ) );

        releasePixels( visual, body.strike( target - body.getLostCount(), hasDirection, placeX, placeY ), false );
    }

    void View::Data::updateBody( Visual & visual, const double deltaTime )
    {
        if ( visual.body == nullptr || visual.body->getMonsterId() != visual.actor.monsterId ) {
            visual.body.reset();
            visual.bodyHp = visual.maxHp;
            if ( visual.hp >= visual.maxHp || visual.hp <= 0 ) {
                return;
            }

            // The creature was hurt somewhere else.
            visual.body = std::make_shared<Body>( getCreatureImages( visual.actor.monsterId ), visual.actor.monsterId, visual.actor.id * 31 );
            visual.body->strike( getLostTarget( visual ), false, 0, 0 );
            visual.bodyHp = visual.hp;
        }

        Body & body = *visual.body;
        body.update( deltaTime );

        if ( visual.hp < visual.bodyHp ) {
            visual.blowX = 0;
            visual.blowY = 0;
            breakBody( visual );
        }
        else if ( visual.hp > visual.bodyHp || visual.hp >= visual.maxHp ) {
            // Wounds are closing.
            const int32_t rest = body.getLostCount() - getLostTarget( visual );
            if ( rest > 0 ) {
                body.restore( std::min( rest, 1 + static_cast<int32_t>( deltaTime * body.getSolidCount() / 2500 ) ) );
            }
            else {
                visual.bodyHp = visual.hp;
            }
        }
    }

    void View::Data::startDeath( Visual & visual )
    {
        const CreatureImages & images = getCreatureImages( visual.actor.monsterId );
        if ( visual.body == nullptr || visual.body->getMonsterId() != visual.actor.monsterId ) {
            visual.body = std::make_shared<Body>( images, visual.actor.monsterId, visual.actor.id * 31 );
        }

        // The last visible pose.
        visual.deathFrame = images.idle.front();
        if ( visual.frames != nullptr && !visual.frames->empty() && visual.frames != &images.wince ) {
            visual.deathFrame = ( *visual.frames )[getFrameIndex( visual )];
        }
        else if ( !images.wince.empty() ) {
            visual.deathFrame = images.wince[images.wince.size() / 2];
        }

        stopStrike( visual );

        visual.isBlasted = time - blastTime < 260 && std::hypot( visual.x - blastX, visual.y - blastY ) < static_cast<float>( tileSize ) * 3.2F;
        visual.blastX = blastX;
        visual.blastY = blastY;

        const float side = visual.isLookingLeft ? -1.0F : 1.0F;
        if ( std::fabs( visual.blowX ) + std::fabs( visual.blowY ) > 0.1F ) {
            visual.body->startCrumbling( visual.blowX * side, visual.blowY * 0.7F );
        }
        else {
            // From top to bottom.
            visual.body->startCrumbling( 0, 0.8F );
        }

        const Matter matter = visual.body->getMatterKind();
        // Hard things fall apart at once.
        visual.isShattered = visual.isShattered || matter == Matter::BONE || matter == Matter::STONE;

        visual.deathTime = 0;
        visual.deathDuration = visual.isBlasted || visual.isShattered ? 90 : 360;
        if ( visual.actor.isBoss || visual.actor.id == heroId ) {
            visual.deathDuration = 800;
        }

        const Pos deathPos{ static_cast<int32_t>( visual.x ) / tileSize, static_cast<int32_t>( visual.y ) / tileSize };
        if ( isVisible( deathPos ) ) {
            const int32_t size = visual.body->getSolidCount();
            bleed( visual, visual.blowX, visual.blowY, std::min( 14 + size / 60, 50 ), visual.isShattered ? 1.6F : 1.0F );
            if ( isLiquid( matter ) && visual.blowElement != Element::FIRE ) {
                pools.push_back( { visual.x + visual.blowX * 5, visual.y + 11, std::min( 6.0F + std::sqrt( static_cast<float>( size ) ) * 0.30F, 21.0F ),
                                   darken( getBloodColor( matter ), 140 ), visual.actor.id, -120, 900 } );
            }
            if ( matter == Matter::STONE || matter == Matter::CLOTH || matter == Matter::BONE ) {
                addParticles( visual.x, visual.y + 4, 20, 14, 70, getBloodColor( matter ), darken( getBloodColor( matter ), 110 ), 0.7F, ParticleKind::DUST, 20, 3 );
            }
        }
        visual.flashTime = flashDuration;
        visual.flashColor = makeColor( 255, 255, 255 );
        if ( isVisible( deathPos ) ) {
            breakIntoChunks( visual );
        }

        // A light shadow makes the future heap visible.
        const Pos pos{ static_cast<int32_t>( visual.x ) / tileSize, static_cast<int32_t>( visual.y ) / tileSize };
        if ( visual.actor.isGhost || visual.isBlasted || !isVisible( pos ) || getType( pos ) != TileType::FLOOR || isGroundReady[getIndex( pos )] == 0 ) {
            return;
        }
        const float radius = 8.0F + std::sqrt( static_cast<float>( visual.body->getSolidCount() ) ) * 0.40F;
        const int32_t bottom = isWallType( getType( { pos.x, pos.y + 1 } ) ) ? tileSize - wallLift : tileSize;
        for ( int32_t py = 0; py < bottom; ++py ) {
            for ( int32_t px = 0; px < tileSize; ++px ) {
                const float dx = ( static_cast<float>( pos.x * tileSize + px ) - visual.x ) / radius;
                const float dy = ( static_cast<float>( pos.y * tileSize + py ) - visual.y - 11 ) / ( radius * 0.45F );
                const float distance = dx * dx + dy * dy;
                if ( distance < 1 ) {
                    coverByShadow( decals.at( pos.x * tileSize + px, pos.y * tileSize + py ), static_cast<uint32_t>( 150 + 100 * distance ) );
                }
            }
        }
    }

    // Whole pieces fly away. Their pixels are removed from the given image.
    void View::Data::cutChunks( const Visual & visual, const Pose & pose, std::vector<uint8_t> & isFree, const std::vector<int32_t> & places, const float maxCount )
    {
        constexpr size_t maxChunks{ 80 };
        const Matter matter = visual.body->getMatterKind();
        const bool isFrozen = visual.actor.has( Status::FROZEN ) || visual.blowElement == Element::ICE;
        if ( places.empty() || ( !isFrozen && ( matter == Matter::MIST || matter == Matter::MAGIC || matter == Matter::FIRE ) ) ) {
            return;
        }

        const fheroes2::Sprite & sprite = *pose.sprite;
        const std::array<Color, 256> & colors = getSpriteColors( sprite );
        const float bodySize = std::sqrt( static_cast<float>( std::max( visual.body->getSolidCount(), 1 ) ) );
        const bool isDeath = visual.deathTime >= 0;

        for ( float rest = maxCount; rest > 0 && chunks.size() < maxChunks; rest -= 1 ) {
            if ( rest < 1 && effectRandom.get( 0, 1 ) > rest ) {
                break;
            }

            int32_t center = places[static_cast<size_t>( effectRandom.getInt( 0, static_cast<int32_t>( places.size() ) - 1 ) )];
            float size = effectRandom.get( 2.6F, std::clamp( bodySize * 0.13F, 4.2F, 7.0F ) );
            // The first piece is the head, places are sorted from top to bottom.
            const bool isHead = isDeath && rest >= maxCount && !getCreatureImages( visual.actor.monsterId ).isWide;
            if ( isHead ) {
                size = std::clamp( bodySize * 0.17F, 5.0F, 7.4F );
                center = places[std::min( places.size() / 90, places.size() - 1 )] + static_cast<int32_t>( size * 0.7F ) * sprite.width();
            }
            const int32_t centerColumn = center % sprite.width();
            const int32_t centerRow = center / sprite.width();
            const int32_t reach = std::min( static_cast<int32_t>( size ), Chunk::maxSize / 2 );

            Chunk chunk;
            chunk.width = reach * 2 + 1;
            chunk.height = reach * 2 + 1;
            int32_t count = 0;
            for ( int32_t dy = -reach; dy <= reach; ++dy ) {
                for ( int32_t dx = -reach; dx <= reach; ++dx ) {
                    const int32_t column = centerColumn + dx;
                    const int32_t row = centerRow + dy;
                    if ( column < 0 || row < 0 || column >= sprite.width() || row >= sprite.height() ) {
                        continue;
                    }
                    const int32_t index = row * sprite.width() + column;
                    const float distance = std::hypot( static_cast<float>( dx ), static_cast<float>( dy ) );
                    if ( isFree[static_cast<size_t>( index )] == 0 || distance > size * ( isHead ? 1.0F : 0.75F + 0.4F * getNoise( column, row, 31 ) ) ) {
                        continue;
                    }
                    Color color = colors[sprite.image()[index]];
                    if ( isFrozen ) {
                        color = blend( color, makeColor( 170, 228, 246 ), 160 );
                    }
                    else if ( distance > size * ( isHead ? 0.95F : 0.72F ) ) {
                        color = blend( color, getInsideColor( matter, column, row ), 140 );
                    }
                    const int32_t visibleX = pose.style.isFlipped ? -dx : dx;
                    chunk.pixels[static_cast<size_t>( ( dy + reach ) * Chunk::maxSize + visibleX + reach )] = color;
                    ++count;
                }
            }
            if ( count < 7 ) {
                continue;
            }
            for ( int32_t dy = -reach; dy <= reach; ++dy ) {
                for ( int32_t dx = -reach; dx <= reach; ++dx ) {
                    const int32_t visibleX = pose.style.isFlipped ? -dx : dx;
                    if ( chunk.pixels[static_cast<size_t>( ( dy + reach ) * Chunk::maxSize + visibleX + reach )] != 0 ) {
                        isFree[static_cast<size_t>( ( centerRow + dy ) * sprite.width() + centerColumn + dx )] = 0;
                    }
                }
            }

            const int32_t visibleColumn = pose.style.isFlipped ? sprite.width() - 1 - centerColumn : centerColumn;
            const float pixelY = static_cast<float>( pose.y ) + static_cast<float>( centerRow ) * pose.style.scaleY;
            chunk.x = static_cast<float>( pose.x ) + static_cast<float>( visibleColumn ) * pose.style.scaleX;
            chunk.y = visual.y + 10 + effectRandom.get( -5.0F, 6.0F );
            chunk.z = std::max( chunk.y - pixelY, 1.0F );
            chunk.kind = isFrozen ? GrainKind::ICE : GrainKind::SOLID;
            chunk.matter = matter;
            // Big pieces are heavy.
            const float power = effectRandom.get( 50.0F, 170.0F ) * std::min( visual.blowPower, 2.0F ) * ( 1.25F - size * 0.08F );
            if ( isDeath && visual.isBlasted ) {
                const float dx = chunk.x - visual.blastX;
                const float dy = chunk.y - visual.blastY;
                const float length = std::max( std::hypot( dx, dy ), 6.0F );
                chunk.speedX = dx / length * power * 1.6F;
                chunk.speedY = dy / length * power * 1.1F;
            }
            else {
                chunk.speedX = visual.blowX * power + effectRandom.get( -55.0F, 55.0F );
                chunk.speedY = visual.blowY * power * 0.8F + effectRandom.get( -36.0F, 36.0F );
            }
            chunk.speedZ = effectRandom.get( 50.0F, 190.0F );
            chunk.spin = effectRandom.get( -13.0F, 13.0F );
            chunk.bouncesLeft = isHead ? 3 : 2;
            chunks.push_back( chunk );
        }
    }

    // The body breaks into pieces at the first moment of the death, the rest of it becomes dust.
    void View::Data::breakIntoChunks( const Visual & visual )
    {
        Pose pose;
        if ( !getPose( visual, pose ) ) {
            return;
        }

        const fheroes2::Sprite & sprite = *pose.sprite;
        const uint8_t * transform = sprite.singleLayer() ? nullptr : sprite.transform();
        std::vector<uint8_t> isFree( static_cast<size_t>( sprite.width() ) * static_cast<size_t>( sprite.height() ), 0 );
        std::vector<int32_t> places;
        for ( int32_t i = 0; i < sprite.width() * sprite.height(); ++i ) {
            if ( ( transform == nullptr || transform[i] == 0 ) && !visual.body->isLost( i % sprite.width() + pose.style.bodyX, i / sprite.width() + pose.style.bodyY ) ) {
                isFree[static_cast<size_t>( i )] = 1;
                places.push_back( i );
            }
        }

        const float solidCount = static_cast<float>( visual.body->getSolidCount() );
        const bool isTorn = ( visual.isShattered || visual.isBlasted ) && visual.actor.id != heroId;
        cutChunks( visual, pose, isFree, places, std::clamp( solidCount / ( isTorn ? 110.0F : 330.0F ), 3.0F, 20.0F ) );

        std::vector<fheroes2::Point> lost;
        for ( const int32_t place : places ) {
            if ( isFree[static_cast<size_t>( place )] == 0 ) {
                lost.emplace_back( place % sprite.width() + pose.style.bodyX, place / sprite.width() + pose.style.bodyY );
            }
        }
        visual.body->remove( lost );
    }

    void View::Data::releasePixels( const Visual & visual, const std::vector<fheroes2::Point> & points, const bool isDeath )
    {
        constexpr size_t maxGrains{ 3000 };

        const Pos place{ static_cast<int32_t>( visual.x ) / tileSize, static_cast<int32_t>( visual.y ) / tileSize };
        Pose pose;
        if ( points.empty() || !isVisible( place ) || !getPose( visual, pose ) ) {
            return;
        }

        const fheroes2::Sprite & sprite = *pose.sprite;
        const uint8_t * transform = sprite.singleLayer() ? nullptr : sprite.transform();
        const int32_t solidCount = std::max( visual.body->getSolidCount(), 1 );

        // Pixels of a giant are bigger, so fewer of them are needed.
        const int32_t step = isDeath && solidCount > 2600 ? 2 : 1;
        // The heap of the whole body.
        const float heapRadius = 5.0F + std::sqrt( static_cast<float>( solidCount ) ) * 0.36F;
        const float heapHeight = std::sqrt( static_cast<float>( solidCount ) ) * 0.24F;

        const Element element = visual.blowElement;
        const float foot = visual.y + 10;
        const Matter matter = visual.body->getMatterKind();
        const bool isFrozen = visual.actor.has( Status::FROZEN ) || element == Element::ICE;

        const std::array<Color, 256> & colors = getSpriteColors( sprite );

        // Whole pieces fly away after strong blows. They are cut out of the lost pixels, so nothing is shown twice.
        static std::vector<uint8_t> isFree;
        isFree.assign( static_cast<size_t>( sprite.width() ) * static_cast<size_t>( sprite.height() ), 0 );
        std::vector<int32_t> places;
        for ( const fheroes2::Point & point : points ) {
            const int32_t column = point.x - pose.style.bodyX;
            const int32_t row = point.y - pose.style.bodyY;
            if ( column >= 0 && row >= 0 && column < sprite.width() && row < sprite.height() ) {
                const int32_t index = row * sprite.width() + column;
                if ( transform == nullptr || transform[index] == 0 ) {
                    isFree[static_cast<size_t>( index )] = 1;
                    places.push_back( index );
                }
            }
        }

        if ( !isDeath && visual.blowPower > 1.15F ) {
            cutChunks( visual, pose, isFree, places, std::min( static_cast<float>( places.size() ) / 34.0F, ( visual.blowPower - 0.75F ) * 3.0F ) );
        }

        for ( const fheroes2::Point & point : points ) {
            const int32_t column = point.x - pose.style.bodyX;
            const int32_t row = point.y - pose.style.bodyY;
            if ( column < 0 || row < 0 || column >= sprite.width() || row >= sprite.height() || ( step > 1 && ( column % step != 0 || row % step != 0 ) ) ) {
                continue;
            }
            const int32_t index = row * sprite.width() + column;
            if ( isFree[static_cast<size_t>( index )] == 0 ) {
                continue;
            }
            if ( grains.size() >= maxGrains ) {
                break;
            }

            Grain grain;
            const int32_t visibleColumn = pose.style.isFlipped ? sprite.width() - 1 - column : column;
            const float pixelX = static_cast<float>( pose.x ) + static_cast<float>( visibleColumn ) * pose.style.scaleX;
            const float pixelY = static_cast<float>( pose.y ) + static_cast<float>( row ) * pose.style.scaleY;
            grain.x = pixelX;
            grain.y = foot + effectRandom.get( -6.0F, 7.0F );
            grain.z = std::max( grain.y - pixelY, 0.0F );
            grain.size = static_cast<int8_t>( step );
            grain.color = colors[sprite.image()[index]];

            if ( isDeath && visual.isBlasted ) {
                const float dx = pixelX - visual.blastX;
                const float dy = grain.y - visual.blastY;
                const float length = std::max( std::hypot( dx, dy ), 6.0F );
                const float power = effectRandom.get( 60.0F, 300.0F );
                grain.speedX = dx / length * power + effectRandom.get( -70.0F, 70.0F );
                grain.speedY = dy / length * power * 0.7F + effectRandom.get( -50.0F, 50.0F );
                grain.speedZ = effectRandom.get( 60.0F, 270.0F );
            }
            else if ( isDeath && effectRandom.get( 0, 1 ) > ( visual.isShattered ? 0.45F : 0.16F ) ) {
                // Exactly to the heap.
                grain.speedZ = effectRandom.get( -20.0F, 34.0F );
                const float part = effectRandom.get( -1.0F, 1.0F ) * effectRandom.get( 0.3F, 1.0F );
                grain.bottom = heapHeight * ( 1 - part * part ) * effectRandom.get( 0.0F, 1.0F );
                const float fall = std::max( grain.z - grain.bottom, 0.0F );
                const float duration = ( grain.speedZ + std::sqrt( grain.speedZ * grain.speedZ + 2 * grainGravity * fall ) ) / grainGravity + 0.03F;
                grain.speedX = ( visual.x + visual.blowX * 5 + part * heapRadius - grain.x ) / duration;
                grain.speedY = ( foot + effectRandom.get( -0.30F, 0.34F ) * heapRadius * ( 1 - std::fabs( part ) * 0.6F ) - grain.y ) / duration;
                grain.bouncesLeft = 0;
            }
            else {
                const float power = effectRandom.get( 30.0F, 190.0F );
                grain.speedX = visual.blowX * power + effectRandom.get( -48.0F, 48.0F );
                grain.speedY = visual.blowY * power * 0.8F + effectRandom.get( -34.0F, 34.0F );
                grain.speedZ = effectRandom.get( 10.0F, 170.0F );
            }

            const float chance = effectRandom.get( 0, 1 );
            if ( visual.actor.isGhost || matter == Matter::MIST || ( matter == Matter::MAGIC && chance < 0.7F ) ) {
                grain.kind = GrainKind::LIGHT;
                grain.color = blend( grain.color, getBloodColor( matter == Matter::MAGIC ? matter : Matter::MIST ), 150 );
            }
            else if ( matter == Matter::FIRE && !isFrozen && chance < 0.75F ) {
                grain.kind = GrainKind::EMBER;
            }
            else if ( isFrozen ) {
                grain.kind = GrainKind::ICE;
                grain.color = blend( grain.color, makeColor( 170, 228, 246 ), 160 );
            }
            else if ( element == Element::FIRE && chance < ( isDeath ? 0.55F : 0.85F ) ) {
                grain.kind = GrainKind::EMBER;
            }
            else if ( element == Element::POISON && chance < ( isDeath ? 0.45F : 0.85F ) ) {
                grain.kind = GrainKind::DROP;
                grain.color = blend( grain.color, makeColor( 96, 190, 40 ), 180 );
                grain.bouncesLeft = 0;
            }
            else if ( ( element == Element::HOLY || element == Element::LIGHTNING ) && chance < ( isDeath ? 0.40F : 0.80F ) ) {
                grain.kind = GrainKind::LIGHT;
                grain.color = blend( grain.color, element == Element::HOLY ? makeColor( 255, 244, 190 ) : makeColor( 190, 220, 255 ), 210 );
            }

            if ( grain.kind == GrainKind::EMBER || grain.kind == GrainKind::LIGHT ) {
                grain.maxLife = effectRandom.get( 0.35F, 1.0F );
                grain.life = grain.maxLife;
                if ( isDeath ) {
                    // They fly up from the falling body.
                    grain.bottom = 0;
                    grain.speedX = grain.speedX * 0.4F + effectRandom.get( -30.0F, 30.0F );
                    grain.speedZ = effectRandom.get( 0.0F, 110.0F );
                }
            }
            grains.push_back( grain );
        }
    }

    void View::Data::updateGrains( const double deltaTime )
    {
        const float seconds = static_cast<float>( deltaTime / 1000 );

        const auto isWallAt = [this]( const float x, const float y ) {
            if ( x < 0 || y < 0 ) {
                return true;
            }
            const TileType type = getType( { static_cast<int32_t>( x ) / tileSize, static_cast<int32_t>( y ) / tileSize } );
            return isWallType( type );
        };

        size_t count = 0;
        for ( size_t i = 0; i < grains.size(); ++i ) {
            Grain & grain = grains[i];

            const bool isGlowing = grain.kind == GrainKind::EMBER || grain.kind == GrainKind::LIGHT;
            if ( isGlowing ) {
                grain.life -= seconds;
                const float drag = std::max( 1 - 2.2F * seconds, 0.0F );
                grain.speedX *= drag;
                grain.speedY *= drag;
                if ( grain.life <= 0 ) {
                    if ( grain.kind == GrainKind::EMBER && getHash( static_cast<int32_t>( i ), static_cast<int32_t>( grain.x ), 3 ) % 3 == 0 ) {
                        settleGrain( grain );
                    }
                    continue;
                }
            }

            const float nextX = grain.x + grain.speedX * seconds;
            if ( isWallAt( nextX, grain.y ) ) {
                grain.speedX *= -0.35F;
            }
            else {
                grain.x = nextX;
            }
            const float nextY = grain.y + grain.speedY * seconds;
            if ( isWallAt( grain.x, nextY ) ) {
                grain.speedY *= -0.35F;
            }
            else {
                grain.y = nextY;
            }

            // The exact formula: the result is the same for any frame rate.
            const float gravity = grain.kind == GrainKind::EMBER ? grainGravity * 0.10F : ( grain.kind == GrainKind::LIGHT ? grainGravity * 0.25F : grainGravity );
            grain.z += grain.speedZ * seconds - gravity * seconds * seconds / 2;
            grain.speedZ -= gravity * seconds;

            if ( grain.z <= grain.bottom && grain.speedZ < 0 ) {
                grain.z = grain.bottom;
                if ( isGlowing ) {
                    grain.speedZ = 0;
                }
                else if ( grain.bouncesLeft > 0 && grain.speedZ < -50 ) {
                    --grain.bouncesLeft;
                    grain.speedZ *= grain.kind == GrainKind::ICE ? -0.50F : -0.36F;
                    grain.speedX *= 0.55F;
                    grain.speedY *= 0.55F;
                }
                else {
                    settleGrain( grain );
                    continue;
                }
            }

            grains[count] = grain;
            ++count;
        }
        grains.resize( count );
    }

    void View::Data::settleGrain( const Grain & grain )
    {
        const Pos pos{ static_cast<int32_t>( grain.x ) / tileSize, static_cast<int32_t>( grain.y ) / tileSize };
        if ( !isInside( pos ) ) {
            return;
        }

        const TileType type = getType( pos );
        if ( type == TileType::WATER ) {
            if ( particles.size() < 1000 && effectRandom.get( 0, 1 ) < 0.2F ) {
                addParticles( grain.x, grain.y, 0, 1, 26, makeColor( 150, 210, 220 ), makeColor( 40, 90, 110 ), 0.3F, ParticleKind::DUST, 200, 1 );
            }
            return;
        }
        if ( isWallType( type ) || type == TileType::CHASM || type == TileType::STAIRS ) {
            return;
        }

        if ( grain.kind == GrainKind::BLOOD ) {
            const int32_t x = static_cast<int32_t>( grain.x );
            const int32_t y = static_cast<int32_t>( grain.y );
            const Color stain = darken( grain.color, 190 );
            for ( int32_t dy = 0; dy < grain.size; ++dy ) {
                for ( int32_t dx = 0; dx <= grain.size; ++dx ) {
                    addStain( x + dx, y + dy, stain );
                }
            }
            return;
        }

        // Old pixels lose their colors a bit: they must not look like something important.
        Color color = darken( grain.color, 205 );
        if ( grain.kind == GrainKind::EMBER ) {
            color = makeColor( 44, 38, 36 );
        }
        color = blend( color, makeColor( 60, 54, 50 ), 50 );

        constexpr size_t maxPieces{ 3000 };
        std::vector<Debris> & pieces = debris[getIndex( pos )];

        const int32_t shift = static_cast<int32_t>( grain.bottom );
        for ( int32_t dy = 0; dy < grain.size; ++dy ) {
            for ( int32_t dx = 0; dx < grain.size; ++dx ) {
                Debris piece;
                piece.x = static_cast<int16_t>( static_cast<int32_t>( grain.x ) + dx );
                piece.y = static_cast<int16_t>( static_cast<int32_t>( grain.y ) - shift + dy );
                // The lower part of the heap is darker.
                const uint32_t power = grain.bottom > 0 ? static_cast<uint32_t>( std::min( 170 + shift * 14, 256 ) ) : 230U;
                // Different brightness looks like small lumps.
                const uint32_t noise = getHash( piece.x, piece.y, 12 ) & 63U;
                piece.color = darken( darken( color, power ), 206 + noise );

                paintDebris( piece );
                if ( pieces.size() < maxPieces ) {
                    pieces.push_back( piece );
                }
            }
        }
    }

    void View::Data::paintDebris( const Debris & piece )
    {
        const Pos pos{ piece.x / tileSize, piece.y / tileSize };
        if ( piece.x < 0 || piece.y < 0 || !isInside( pos ) || isWallType( getType( pos ) ) || isGroundReady[getIndex( pos )] == 0 ) {
            return;
        }
        // This place belongs to the top of the wall.
        if ( piece.y % tileSize >= tileSize - wallLift && isWallType( getType( { pos.x, pos.y + 1 } ) ) ) {
            return;
        }
        // The floor is still visible under stains.
        cover( decals.at( piece.x, piece.y ), piece.color, piece.isStain ? 118 : 256 );
    }

    void View::Data::addStain( const int32_t x, const int32_t y, const Color color )
    {
        const Pos pos{ x / tileSize, y / tileSize };
        if ( x < 0 || y < 0 || !isInside( pos ) ) {
            return;
        }
        const TileType type = getType( pos );
        if ( isWallType( type ) || type == TileType::WATER || type == TileType::CHASM || type == TileType::STAIRS ) {
            return;
        }

        constexpr size_t maxPieces{ 3000 };
        std::vector<Debris> & pieces = debris[getIndex( pos )];
        if ( pieces.size() >= maxPieces ) {
            return;
        }
        Debris piece;
        piece.x = static_cast<int16_t>( x );
        piece.y = static_cast<int16_t>( y );
        piece.color = color;
        piece.isStain = true;
        paintDebris( piece );
        pieces.push_back( piece );
    }

    // Drops, splinters, embers or light, it depends on the creature.
    void View::Data::bleed( const Visual & visual, const float directionX, const float directionY, const int32_t count, const float power )
    {
        const Pos place{ static_cast<int32_t>( visual.x ) / tileSize, static_cast<int32_t>( visual.y ) / tileSize };
        constexpr size_t maxGrains{ 2600 };
        if ( !isVisible( place ) || grains.size() + static_cast<size_t>( count ) > maxGrains ) {
            return;
        }

        const CreatureImages & images = getCreatureImages( visual.actor.monsterId );
        const Matter matter = getMatter( visual.actor.monsterId );
        const bool isFrozen = visual.actor.has( Status::FROZEN );
        const Color color = isFrozen ? makeColor( 190, 232, 248 ) : getBloodColor( matter );
        const float bodyHeight = static_cast<float>( std::min( images.height, 110 ) );

        for ( int32_t i = 0; i < count; ++i ) {
            Grain grain;
            grain.x = visual.x + effectRandom.get( -5.0F, 5.0F );
            grain.y = visual.y + 10 + effectRandom.get( -4.0F, 5.0F );
            grain.z = bodyHeight * effectRandom.get( 0.30F, 0.65F );
            const float speed = effectRandom.get( 20.0F, 150.0F ) * power;
            grain.speedX = directionX * speed + effectRandom.get( -46.0F, 46.0F ) * power;
            grain.speedY = directionY * speed * 0.8F + effectRandom.get( -34.0F, 34.0F ) * power;
            grain.speedZ = effectRandom.get( 0.0F, 130.0F ) * power;
            grain.color = darken( color, static_cast<uint32_t>( effectRandom.getInt( 150, 256 ) ) );
            grain.size = static_cast<int8_t>( effectRandom.get( 0, 1 ) < 0.35F ? 2 : 1 );

            if ( isFrozen ) {
                grain.kind = GrainKind::ICE;
            }
            else if ( isLiquid( matter ) ) {
                grain.kind = GrainKind::BLOOD;
                grain.bouncesLeft = 0;
            }
            else if ( matter == Matter::FIRE || matter == Matter::MIST || matter == Matter::MAGIC ) {
                grain.kind = matter == Matter::FIRE ? GrainKind::EMBER : GrainKind::LIGHT;
                grain.maxLife = effectRandom.get( 0.25F, 0.7F );
                grain.life = grain.maxLife;
            }
            grains.push_back( grain );
        }
    }

    void View::Data::updateChunks( const double deltaTime )
    {
        const float seconds = static_cast<float>( deltaTime / 1000 );
        const auto isWallAt = [this]( const float x, const float y ) {
            return x < 0 || y < 0 || isWallType( getType( { static_cast<int32_t>( x ) / tileSize, static_cast<int32_t>( y ) / tileSize } ) );
        };

        size_t count = 0;
        for ( size_t i = 0; i < chunks.size(); ++i ) {
            Chunk & chunk = chunks[i];
            const float nextX = chunk.x + chunk.speedX * seconds;
            if ( isWallAt( nextX, chunk.y ) ) {
                chunk.speedX *= -0.4F;
            }
            else {
                chunk.x = nextX;
            }
            const float nextY = chunk.y + chunk.speedY * seconds;
            if ( isWallAt( chunk.x, nextY ) ) {
                chunk.speedY *= -0.4F;
            }
            else {
                chunk.y = nextY;
            }
            chunk.z += chunk.speedZ * seconds - grainGravity * seconds * seconds / 2;
            chunk.speedZ -= grainGravity * seconds;
            chunk.angle += chunk.spin * seconds;

            if ( chunk.z <= 0 && chunk.speedZ < 0 ) {
                chunk.z = 0;
                if ( isLiquid( chunk.matter ) && chunk.kind != GrainKind::ICE ) {
                    const Color blood = darken( getBloodColor( chunk.matter ), 180 );
                    for ( int32_t j = 0; j < 7; ++j ) {
                        addStain( static_cast<int32_t>( chunk.x + effectRandom.get( -4.0F, 4.0F ) ), static_cast<int32_t>( chunk.y + effectRandom.get( -2.0F, 3.0F ) ),
                                  blood );
                    }
                }
                if ( chunk.bouncesLeft <= 0 || chunk.speedZ > -45 ) {
                    settleChunk( chunk );
                    continue;
                }
                --chunk.bouncesLeft;
                chunk.speedZ *= -0.38F;
                chunk.speedX *= 0.55F;
                chunk.speedY *= 0.55F;
                chunk.spin *= 0.6F;
            }

            if ( count != i ) {
                chunks[count] = chunk;
            }
            ++count;
        }
        chunks.resize( count );
    }

    void View::Data::settleChunk( const Chunk & chunk )
    {
        const Pos pos{ static_cast<int32_t>( chunk.x ) / tileSize, static_cast<int32_t>( chunk.y ) / tileSize };
        if ( !isInside( pos ) ) {
            return;
        }
        const TileType type = getType( pos );
        if ( type == TileType::WATER ) {
            addParticles( chunk.x, chunk.y, 0, 6, 46, makeColor( 150, 210, 220 ), makeColor( 40, 90, 110 ), 0.4F, ParticleKind::DUST, 200, 2 );
            return;
        }
        if ( isWallType( type ) || type == TileType::CHASM || type == TileType::STAIRS ) {
            return;
        }

        const float cosine = std::cos( chunk.angle );
        const float sine = std::sin( chunk.angle );
        const int32_t radius = chunk.getRadius();
        const int32_t centerX = static_cast<int32_t>( chunk.x );
        const int32_t centerY = static_cast<int32_t>( chunk.y );
        constexpr size_t maxPieces{ 3000 };

        for ( int32_t dy = -radius; dy <= radius; ++dy ) {
            for ( int32_t dx = -radius; dx <= radius; ++dx ) {
                Color color = chunk.getPixel( dx, dy, cosine, sine );
                if ( color == 0 ) {
                    if ( chunk.getPixel( dx, dy - 1, cosine, sine ) != 0 ) {
                        // The shadow makes the piece different from a picture on the floor.
                        addStain( centerX + dx, centerY + dy, makeColor( 8, 5, 6 ) );
                        addStain( centerX + dx, centerY + dy, makeColor( 8, 5, 6 ) );
                    }
                    continue;
                }

                Debris piece;
                piece.x = static_cast<int16_t>( centerX + dx );
                piece.y = static_cast<int16_t>( centerY + dy );
                const Pos piecePos{ piece.x / tileSize, piece.y / tileSize };
                if ( piece.x < 0 || piece.y < 0 || !isInside( piecePos ) || isWallType( getType( piecePos ) ) || getType( piecePos ) == TileType::STAIRS
                     || getType( piecePos ) == TileType::CHASM || getType( piecePos ) == TileType::WATER ) {
                    continue;
                }
                color = blend( darken( color, 215 ), makeColor( 60, 54, 50 ), 40 );
                const uint32_t noise = getHash( piece.x, piece.y, 12 ) & 63U;
                piece.color = darken( color, 206 + noise );
                paintDebris( piece );
                std::vector<Debris> & pieces = debris[getIndex( piecePos )];
                if ( pieces.size() < maxPieces ) {
                    pieces.push_back( piece );
                }
            }
        }
    }

    void View::Data::updatePools( const double deltaTime )
    {
        for ( Pool & pool : pools ) {
            const auto getRadius = [&pool]() {
                const float rest = 1 - static_cast<float>( std::clamp( pool.time / pool.duration, 0.0, 1.0 ) );
                return pool.radius * ( 1 - rest * rest );
            };
            const float before = pool.time <= 0 ? -1.0F : getRadius();
            pool.time += deltaTime;
            if ( pool.time <= 0 ) {
                continue;
            }
            const float after = getRadius();

            const int32_t reach = static_cast<int32_t>( pool.radius * 1.4F ) + 1;
            for ( int32_t dy = -reach; dy <= reach; ++dy ) {
                for ( int32_t dx = -reach; dx <= reach; ++dx ) {
                    const float fx = static_cast<float>( dx );
                    const float fy = static_cast<float>( dy ) * 1.7F;
                    // The border is uneven.
                    const float noise = getSmoothNoise( fx / 5.0F, fy / 5.0F, 1024, pool.seed );
                    const float distance = std::hypot( fx, fy ) / ( 0.62F + 0.76F * noise );
                    if ( distance > before && distance <= after ) {
                        const int32_t x = static_cast<int32_t>( pool.x ) + dx;
                        const int32_t y = static_cast<int32_t>( pool.y ) + dy;
                        addStain( x, y, pool.color );
                        if ( distance < pool.radius * 0.72F ) {
                            addStain( x, y, darken( pool.color, 170 ) );
                        }
                    }
                }
            }
        }
        pools.erase( std::remove_if( pools.begin(), pools.end(), []( const Pool & pool ) { return pool.time >= pool.duration; } ), pools.end() );
    }

    void View::Data::prepareTile( const Pos & pos )
    {
        bakeTile( pos );
        for ( const Debris & piece : debris[getIndex( pos )] ) {
            paintDebris( piece );
        }
    }

    std::vector<VisibleTarget> View::Data::getVisibleTargets() const
    {
        std::vector<VisibleTarget> targets;
        for ( const Visual & visual : visuals ) {
            if ( visual.actor.id == heroId || visual.deathTime >= 0 || visual.hp <= 0 || !World::isHostile( visual.actor ) ) {
                continue;
            }
            const Pos pos{ static_cast<int32_t>( visual.x ) / tileSize, static_cast<int32_t>( visual.y ) / tileSize };
            if ( !isVisible( pos ) ) {
                continue;
            }
            targets.push_back( { visual.actor.id, visual.x, visual.y, visual.actor.isBoss ? 30.0F : ( getCreatureImages( visual.actor.monsterId ).isWide ? 22.0F : 16.0F ) } );
        }
        return targets;
    }

    void View::Data::updateHeroStrikes( const double deltaTime )
    {
        const Visual * hero = getVisual( heroId );
        if ( hero == nullptr ) {
            return;
        }

        const std::vector<VisibleTarget> targets = getVisibleTargets();
        heroShots.update( deltaTime, hero->x, hero->y, targets, [this]( const Pos & pos ) { return !isInside( pos ) || world.isOpaque( pos ); } );

        if ( blowDelay < 0 ) {
            return;
        }
        blowDelay -= deltaTime;
        if ( blowDelay > 0 ) {
            return;
        }
        blowDelay = -1;

        // The nearest one in front of the hero.
        const float reach = static_cast<float>( std::max( world.stats.reach, 1 ) * tileSize ) + 10;
        const VisibleTarget * best = nullptr;
        float bestDistance = 0;
        for ( const VisibleTarget & target : targets ) {
            const float dx = target.x - hero->x;
            const float dy = target.y - hero->y;
            const float ahead = blowDirection.x != 0 ? dx * static_cast<float>( blowDirection.x ) : dy * static_cast<float>( blowDirection.y );
            const float aside = std::fabs( blowDirection.x != 0 ? dy : dx );
            if ( ahead > -4 && ahead - target.radius <= reach && aside <= target.radius + 18 && ( best == nullptr || ahead < bestDistance ) ) {
                best = &target;
                bestDistance = ahead;
            }
        }
        if ( best == nullptr ) {
            return;
        }

        // Weapons do not work through walls.
        const Pos from{ static_cast<int32_t>( hero->x ) / tileSize, static_cast<int32_t>( hero->y ) / tileSize };
        const Pos to{ static_cast<int32_t>( best->x ) / tileSize, static_cast<int32_t>( best->y ) / tileSize };
        if ( getRange( from, to ) <= 1 || world.hasLineOfSight( from, to ) ) {
            blowHits.push_back( { best->actorId, blowDirection } );
        }
    }

    void View::Data::startFlight( const Flight & flight )
    {
        const Color color = getProjectileColor( flight.kind );
        const float length = std::max( std::hypot( flight.toX - flight.fromX, flight.toY - flight.fromY ), 1.0F );
        const float x = flight.fromX + ( flight.toX - flight.fromX ) / length * 17;
        const float y = flight.fromY + ( flight.toY - flight.fromY ) / length * 17;
        addParticles( x, y + 12, 12, 5, 70, color, darken( color, 90 ), 0.22F, ParticleKind::SPARK, 0, 2 );
    }

    void View::Data::endFlight( const Flight & flight )
    {
        const Color color = getProjectileColor( flight.kind );
        const float length = std::max( std::hypot( flight.toX - flight.fromX, flight.toY - flight.fromY ), 1.0F );
        const float dx = ( flight.toX - flight.fromX ) / length;
        const float dy = ( flight.toY - flight.fromY ) / length;

        // Splinters fly back and aside.
        const bool isSolid = flight.kind == Projectile::ARROW || flight.kind == Projectile::BONE || flight.kind == Projectile::ROCK;
        const int32_t count = isSolid ? 8 : 16;
        for ( int32_t i = 0; i < count; ++i ) {
            Particle particle;
            particle.x = flight.toX - dx * 6;
            particle.y = flight.toY + 12 - dy * 6;
            particle.z = 12;
            const float power = effectRandom.get( 30.0F, 150.0F );
            particle.speedX = -dx * power + effectRandom.get( -80.0F, 80.0F );
            particle.speedY = -dy * power + effectRandom.get( -60.0F, 60.0F );
            particle.speedZ = effectRandom.get( 0.0F, 110.0F );
            particle.gravity = isSolid ? 380.0F : 40.0F;
            particle.drag = 2.5F;
            particle.maxLife = effectRandom.get( 0.18F, 0.40F );
            particle.life = particle.maxLife;
            particle.start = color;
            particle.end = darken( color, 80 );
            particle.size = 2;
            particle.kind = isSolid ? ParticleKind::DUST : ParticleKind::SPARK;
            particles.push_back( particle );
        }
        if ( !isSolid ) {
            waves.push_back( { flight.toX, flight.toY + 6, 30, color, 0, 170 } );
        }
    }

    void View::Data::updateEffects( const double deltaTime )
    {
        const float seconds = static_cast<float>( deltaTime / 1000 );

        if ( const Visual * hero = getVisual( heroId ); hero != nullptr && world.state != RunState::DEAD ) {
            powerEffects.update( deltaTime, world.items, hero->x, hero->y, hero->isLookingLeft );
        }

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

        updateGrains( deltaTime );
        updateChunks( deltaTime );
        updatePools( deltaTime );

        updateHeroStrikes( deltaTime );

        for ( Flight & flight : flights ) {
            const bool isWaiting = flight.time < 0;
            flight.time += deltaTime;
            if ( flight.time < 0 ) {
                continue;
            }
            if ( isWaiting ) {
                startFlight( flight );
            }
            if ( flight.time >= flight.duration ) {
                endFlight( flight );
            }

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
        for ( Slash & slash : slashes ) {
            slash.time += deltaTime;
        }
        clean( slashes );
        for ( Echo & echo : echoes ) {
            echo.time += deltaTime;
        }
        clean( echoes );
        for ( Label & label : labels ) {
            label.time += deltaTime;
        }
        clean( labels );

        for ( Puff & puff : puffs ) {
            puff.time += deltaTime;
            if ( puff.time > 0 ) {
                const float drag = std::max( 1 - 5 * seconds, 0.0F );
                puff.x += puff.speedX * seconds;
                puff.y += puff.speedY * seconds;
                puff.speedX *= drag;
                puff.speedY *= drag;
            }
        }
        clean( puffs );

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
                    const bool isHot = world.floor.theme == Theme::FURNACE;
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
            flameSpeedX = 0;
            flameSpeedY = 0;
            flameWay = 0;
            torchLightX = flameX;
            torchLightY = flameY;
            torchShift = 0;
            isCameraReady = true;
        }

        // The camera looks forward while the hero walks. This shift changes slowly.
        const bool isWalking = hero != nullptr && !hero->path.empty();
        double directionX = isWalking ? world.hero.facing.x : 0;
        double directionY = isWalking ? world.hero.facing.y : 0;
        if ( isHeroFree ) {
            directionX = std::clamp( static_cast<double>( heroSpeedX ) * stepDuration / tileSize, -1.0, 1.0 );
            directionY = std::clamp( static_cast<double>( heroSpeedY ) * stepDuration / tileSize, -1.0, 1.0 );
        }
        const double lookSpeed = 1.0 - std::exp( -deltaTime / 420.0 );
        lookX += ( directionX * 30.0 - lookX ) * lookSpeed;
        lookY += ( directionY * 22.0 - lookY ) * lookSpeed;

        // A critically damped spring: the exact solution does not depend on the frame rate and never goes too far.
        const auto follow = [deltaTime]( double & position, double & speed, const double target ) {
            constexpr double stiffness{ 1.0 / 62.0 };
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

        // Blows push the camera and a spring returns it.
        const auto swing = [deltaTime]( double & position, double & speed ) {
            for ( double timeLeft = std::min( deltaTime, 100.0 ); timeLeft > 0; timeLeft -= 2 ) {
                const double part = std::min( timeLeft, 2.0 ) / 1000;
                speed += ( -position * 700 - speed * 36 ) * part;
                position += speed * part;
            }
        };
        swing( kickX, kickSpeedX );
        swing( kickY, kickSpeedY );
        shakeX += kickX;
        shakeY += kickY;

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

        // A sum of slow waves and random bursts looks like a living flame. Quick or strong changes would make the whole picture blink.
        flicker = 1.0 + 0.018 * std::sin( time * 0.0061 ) + 0.013 * std::sin( time * 0.0143 + 1.3 )
                  + 0.07 * ( static_cast<double>( getSmoothNoise( static_cast<float>( std::fmod( time / 130, 1024.0 ) ), 0.5F, 1024, 5 ) ) - 0.5 );
        if ( world.torch > 0 && world.torch < 20 ) {
            // It is about to go out.
            flicker -= std::max( 0.0, std::sin( time * 0.009 ) * std::sin( time * 0.0231 ) ) * 0.22;
        }

        hurtPower = std::max( hurtPower - static_cast<float>( deltaTime / 420 ), 0.0F );

        bombTime += deltaTime;
        if ( hasShadow ) {
            const float shadowSpeed = static_cast<float>( 1.0 - std::exp( -deltaTime / 90.0 ) );
            shadowX += ( getCenterX( shadowPos ) - shadowX ) * shadowSpeed;
            shadowY += ( getCenterY( shadowPos ) - shadowY ) * shadowSpeed;
        }

        if ( hero != nullptr ) {
            const float shift = std::max( 21.0F, static_cast<float>( getCreatureImages( hero->actor.monsterId ).width ) * 0.5F + 5 );
            const float side = hero->isLookingLeft ? shift : -shift;

            // It hangs on an invisible spring: it is always a bit late, flies too far and comes back. This is the exact solution, so the frame rate does not matter.
            const auto fly = [deltaTime]( float & position, float & speed, const float target ) {
                constexpr double frequency{ 1.0 / 72.0 };
                constexpr double damping{ 0.5 * frequency };
                const double swinging = std::sqrt( frequency * frequency - damping * damping );
                const double difference = static_cast<double>( position - target );
                const double decay = std::exp( -damping * deltaTime );
                const double cosine = std::cos( swinging * deltaTime );
                const double sine = std::sin( swinging * deltaTime );
                const double second = ( static_cast<double>( speed ) + damping * difference ) / swinging;
                position = target + static_cast<float>( decay * ( difference * cosine + second * sine ) );
                speed = static_cast<float>( decay * ( static_cast<double>( speed ) * cosine - ( damping * second + swinging * difference ) * sine ) );
            };
            const float lastX = flameX;
            const float lastY = flameY;
            // When it has nowhere to fly it draws a lazy eight in the air.
            fly( flameX, flameSpeedX, hero->x + side + static_cast<float>( 5.5 * std::sin( time * 0.0013 ) + 1.5 * std::sin( time * 0.0037 + 1 ) ) );
            fly( flameY, flameSpeedY, hero->y + static_cast<float>( 2.5 * std::sin( time * 0.0026 ) ) );

            // It flies over the head when the hero turns around.
            const float bodyHeight = static_cast<float>( std::min( getCreatureImages( hero->actor.monsterId ).height, 90 ) );
            const float above = std::max( 1 - std::fabs( flameX - hero->x ) / shift, 0.0F );
            const float goalZ = 29 + 4 * std::sin( static_cast<float>( time ) * 0.0031F ) + 1.5F * std::sin( static_cast<float>( time ) * 0.0067F )
                                 + std::max( bodyHeight - 24, 14.0F ) * above * above * ( 3 - 2 * above );
            flameZ += ( goalZ - flameZ ) * static_cast<float>( 1.0 - std::exp( -deltaTime / 45.0 ) );

            // A trail of magical sparks.
            if ( isBurning ) {
                flameWay += std::min( std::hypot( flameX - lastX, flameY - lastY ), 60.0F );
                for ( ; flameWay > 9; flameWay -= 9 ) {
                    const bool isGold = effectRandom.get( 0, 1 ) < 0.45F;
                    addParticles( flameX, flameY, flameZ + 4, 1, 14, isGold ? makeColor( 255, 226, 130 ) : makeColor( 214, 160, 255 ),
                                  isGold ? makeColor( 214, 90, 20 ) : makeColor( 96, 40, 190 ), 0.75F, ParticleKind::SPARK, -14, 1 );
                }
            }

            // The pointer turns to the direction of the hero by the shortest way.
            float goalX = static_cast<float>( world.hero.facing.x );
            float goalY = static_cast<float>( world.hero.facing.y );
            if ( isHeroFree && std::hypot( heroSpeedX, heroSpeedY ) > 0.03F ) {
                goalX = heroSpeedX;
                goalY = heroSpeedY;
            }
            if ( std::fabs( goalX ) + std::fabs( goalY ) > 0 ) {
                const float difference = std::remainder( std::atan2( goalY, goalX ) - ringAngle, static_cast<float>( pi ) * 2 );
                ringAngle += difference * static_cast<float>( 1.0 - std::exp( -deltaTime / 60.0 ) );
            }

            // The light swings less than the flame, otherwise all shadows would jump when the hero turns around. It never gets into walls.
            const float lightSpeed = static_cast<float>( 1.0 - std::exp( -deltaTime / 170.0 ) );
            torchShift += ( side * 0.6F - torchShift ) * lightSpeed;
            constexpr float margin{ 9 };
            const float reach = std::fabs( torchShift ) + margin;
            const float direction = torchShift < 0 ? -1.0F : 1.0F;
            const ShadowMap map = makeShadowMap( hero->x, hero->y, reach + 1 );
            const float freeWay = map.distances[direction < 0 ? static_cast<size_t>( ShadowMap::rayCount ) / 2 : 0];
            torchLightX = hero->x + direction * std::min( std::fabs( torchShift ), std::max( freeWay - margin, 0.0F ) );
            torchLightY = hero->y + 4;
            if ( isBurning && effectRandom.get( 0, 1 ) < static_cast<float>( deltaTime / 1000 ) * 9 ) {
                addParticles( flameX, flameY + 1, flameZ + 26, 1, 26, makeColor( 255, 226, 120 ), makeColor( 210, 60, 10 ), 0.9F, ParticleKind::SPARK, -60, 1 );
            }
        }
    }

    // ---------------------------------------------------------------- Light

    ShadowMap View::Data::makeShadowMap( const float x, const float y, const float radius ) const
    {
        ShadowMap map;
        map.x = x;
        map.y = y;

        const auto getTile = []( const float value ) { return static_cast<int32_t>( std::floor( value / static_cast<float>( tileSize ) ) ); };

        for ( int32_t i = 0; i < ShadowMap::rayCount; ++i ) {
            const double angle = pi * 2 * i / ShadowMap::rayCount;
            const float directionX = static_cast<float>( std::cos( angle ) );
            const float directionY = static_cast<float>( std::sin( angle ) );
            const int32_t stepX = directionX < 0 ? -1 : 1;
            const int32_t stepY = directionY < 0 ? -1 : 1;

            // From one border of tiles to another.
            const float tileLengthX = static_cast<float>( tileSize ) / std::max( std::fabs( directionX ), 0.0001F );
            const float tileLengthY = static_cast<float>( tileSize ) / std::max( std::fabs( directionY ), 0.0001F );
            Pos tile{ getTile( x ), getTile( y ) };
            const float partX = x / static_cast<float>( tileSize ) - static_cast<float>( tile.x );
            const float partY = y / static_cast<float>( tileSize ) - static_cast<float>( tile.y );
            float nextX = ( stepX > 0 ? 1 - partX : partX ) * tileLengthX;
            float nextY = ( stepY > 0 ? 1 - partY : partY ) * tileLengthY;

            float distance = 0;
            while ( distance < radius ) {
                if ( nextX < nextY ) {
                    distance = nextX;
                    nextX += tileLengthX;
                    tile.x += stepX;
                }
                else {
                    distance = nextY;
                    nextY += tileLengthY;
                    tile.y += stepY;
                }
                if ( isBlockingLight( getType( tile ) ) ) {
                    break;
                }
            }
            map.distances[static_cast<size_t>( i )] = std::min( distance, radius );
        }
        map.distances.back() = map.distances.front();

        return map;
    }

    // 1 is a completely lit place, 0 is a shadow.
    float View::Data::getShadow( const ShadowMap & map, const float x, const float y ) const
    {
        float targetX = x;
        float targetY = y;
        float power = 1;

        constexpr float size{ static_cast<float>( tileSize ) };
        const Pos tile{ static_cast<int32_t>( std::floor( x / size ) ), static_cast<int32_t>( std::floor( y / size ) ) };
        if ( isBlockingLight( getType( tile ) ) ) {
            // The nearest open side of the wall is lit instead of its inner part.
            const float tileX = static_cast<float>( tile.x ) * size;
            const float tileY = static_cast<float>( tile.y ) * size;
            const auto isOpen = [this, &tile]( const int32_t dx, const int32_t dy ) { return !isBlockingLight( getType( { tile.x + dx, tile.y + dy } ) ); };

            constexpr float gap{ 2 };
            // The light becomes weaker on the top of the wall.
            constexpr float depth{ 58 };

            if ( isOpen( 0, 1 ) ) {
                // This is the front side, it is seen in its full height. It is dark if the light is behind it.
                targetY = tileY + size + gap;
                power = std::clamp( ( map.y - tileY - size ) / 16 + 0.4F, 0.25F, 1.0F );
            }
            else {
                float shortest = depth;
                const auto check = [&shortest, &targetX, &targetY]( const float distance, const float sideX, const float sideY ) {
                    if ( distance < shortest ) {
                        shortest = distance;
                        targetX = sideX;
                        targetY = sideY;
                    }
                };

                const float fromLeft = x - tileX;
                const float fromTop = y - tileY;
                if ( isOpen( 0, -1 ) ) {
                    check( fromTop, x, tileY - gap );
                }
                if ( isOpen( -1, 0 ) ) {
                    check( fromLeft, tileX - gap, y );
                }
                if ( isOpen( 1, 0 ) ) {
                    check( size - fromLeft, tileX + size + gap, y );
                }
                for ( const int32_t dx : { -1, 1 } ) {
                    for ( const int32_t dy : { -1, 1 } ) {
                        if ( isOpen( dx, dy ) ) {
                            const float cornerX = dx < 0 ? fromLeft : size - fromLeft;
                            const float cornerY = dy < 0 ? fromTop : size - fromTop;
                            check( std::hypot( cornerX, cornerY ), dx < 0 ? tileX - gap : tileX + size + gap, dy < 0 ? tileY - gap : tileY + size + gap );
                        }
                    }
                }
                if ( shortest >= depth ) {
                    return 0;
                }
                power = 1 - shortest / depth;
            }
        }

        const float dx = targetX - map.x;
        const float dy = targetY - map.y;
        const float distance = std::hypot( dx, dy );
        if ( distance < 12 ) {
            return power;
        }

        // The flame has a size, so shadows have soft borders: several neighbouring rays are checked.
        constexpr int32_t mask{ ShadowMap::rayCount - 1 };
        const float ray = std::atan2( dy, dx ) * static_cast<float>( ShadowMap::rayCount / ( pi * 2 ) );
        const float spread = 1.5F + 90.0F / std::max( distance, 30.0F );
        float lit = 0;
        for ( const float shift : { -2.0F, -1.0F, 0.0F, 1.0F, 2.0F } ) {
            const float position = ray + shift * spread;
            const float base = std::floor( position );
            const int32_t index = static_cast<int32_t>( base ) & mask;
            const float reach = map.distances[static_cast<size_t>( index )]
                                + ( map.distances[static_cast<size_t>( index ) + 1] - map.distances[static_cast<size_t>( index )] ) * ( position - base );
            lit += std::clamp( ( reach - distance ) / 14 + 1.0F, 0.0F, 1.0F );
        }
        return power * lit / 5;
    }

    LightMask View::Data::makeMask( const float x, const float y, const float radius ) const
    {
        const ShadowMap map = makeShadowMap( x, y, radius );

        LightMask mask;
        mask.firstColumn = static_cast<int32_t>( std::floor( ( x - radius ) / static_cast<float>( lightStep ) ) );
        mask.firstRow = static_cast<int32_t>( std::floor( ( y - radius ) / static_cast<float>( lightStep ) ) );
        mask.columns = static_cast<int32_t>( radius ) * 2 / lightStep + 3;
        mask.rows = mask.columns;
        mask.values.reserve( static_cast<size_t>( mask.columns ) * static_cast<size_t>( mask.rows ) );
        for ( int32_t j = 0; j < mask.rows; ++j ) {
            for ( int32_t i = 0; i < mask.columns; ++i ) {
                mask.values.push_back(
                    getShadow( map, static_cast<float>( ( mask.firstColumn + i ) * lightStep ), static_cast<float>( ( mask.firstRow + j ) * lightStep ) ) );
            }
        }
        return mask;
    }

    const LightMask & View::Data::getMask( const Pos & pos, const float x, const float y, const float radius )
    {
        // Lights in the middle of the same tile share one mask, it must be big enough for all of them.
        constexpr float commonRadius{ 136 };
        const bool isBig = radius > commonRadius;
        const int32_t key = ( pos.y * width + pos.x ) * 2 + ( isBig ? 1 : 0 );
        const auto iter = masks.find( key );
        if ( iter != masks.end() ) {
            return iter->second;
        }
        return masks.emplace( key, makeMask( x, y, isBig ? 240.0F : commonRadius ) ).first->second;
    }

    void View::Data::collectLights()
    {
        lights.clear();
        temporaryMasks.clear();

        const int32_t firstX = std::max( left / tileSize - 5, 0 );
        const int32_t firstY = std::max( top / tileSize - 5, 0 );
        const int32_t lastX = std::min( ( left + scene.width ) / tileSize + 5, width - 1 );
        const int32_t lastY = std::min( ( top + scene.height ) / tileSize + 5, height - 1 );

        const auto addSource = [this]( const float x, const float y, const float radius, const Rgb & color, const Pos & pos ) {
            lights.push_back( { x, y, radius, color, &getMask( pos, x, y, radius ) } );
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
                    = 1.0F + 0.03F * std::sin( static_cast<float>( time ) * 0.0067F + phase ) + 0.025F * std::sin( static_cast<float>( time ) * 0.0157F + phase * 3 );
                const float centerX = getCenterX( pos );
                const float centerY = getCenterY( pos );

                if ( cell.torch == WallTorch::BURNING ) {
                    const bool isFront = !isWallType( getType( { x, y + 1 } ) );
                    const bool isAtLeft = !isFront && !isWallType( getType( { x - 1, y } ) );
                    // The light must not be inside of the wall.
                    const float sideX = isFront ? 0.0F : ( isAtLeft ? -30.0F : 30.0F );
                    addSource( centerX + sideX, centerY + ( isFront ? 34.0F : 0.0F ), 215.0F * wave, Rgb{ 1.00F, 0.68F, 0.38F } * wave, pos );
                }
                // Lava, crystals and mushrooms.
                if ( groundTiles[getIndex( pos )] != nullptr ) {
                    const Rgb & glow = groundTiles[getIndex( pos )]->light;
                    const float strongest = std::max( { glow.r, glow.g, glow.b } );
                    if ( strongest > 0.008F ) {
                        const float power = std::min( std::sqrt( strongest ) * 1.6F, 0.85F ) * ( 0.92F + 0.08F * std::sin( static_cast<float>( time ) * 0.0021F + phase ) );
                        addSource( centerX, centerY, 100.0F, glow * ( power / strongest ), pos );
                    }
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
                addSource( x, y, 70, pickup.value == 2 ? Rgb{ 0.80F, 0.10F, 0.10F } : Rgb{ 0.40F, 0.32F, 0.12F }, pickup.pos );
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
            // These lights move, so their shadows do it too.
            const auto addMovingSource = [this, &visual]( const float radius, const Rgb & color ) {
                temporaryMasks.push_back( makeMask( visual.x, visual.y, radius ) );
                lights.push_back( { visual.x, visual.y, radius, color, &temporaryMasks.back() } );
            };
            if ( visual.actor.has( Status::BURNING ) || visual.actor.monsterId == Monster::FIRE_ELEMENT || visual.actor.monsterId == Monster::PHOENIX ) {
                addMovingSource( 105, { 0.90F, 0.46F, 0.20F } );
            }
            else if ( visual.actor.has( Status::FROZEN ) ) {
                addMovingSource( 70, { 0.16F, 0.40F, 0.52F } );
            }
        }

        // Short effects are free of masks: they are so quick that nobody will notice.
        for ( const Flight & flight : flights ) {
            const float progress = static_cast<float>( std::clamp( flight.time / flight.duration, 0.0, 1.0 ) );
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
                { flight.fromX + ( flight.toX - flight.fromX ) * progress, flight.fromY + ( flight.toY - flight.fromY ) * progress + 12, 130, color, nullptr } );
        }

        for ( const EffectLight & light : heroShots.getLights() ) {
            lights.push_back( { light.x, light.y, light.radius, { light.red, light.green, light.blue }, nullptr } );
        }
        addShotLights();

        for ( const EffectLight & light : powerEffects.getLights() ) {
            const Pos pos{ static_cast<int32_t>( light.x ) / tileSize, static_cast<int32_t>( light.y ) / tileSize };
            if ( isInside( pos ) && !isWallType( getType( pos ) ) ) {
                addSource( getCenterX( pos ), getCenterY( pos ), light.radius, { light.red, light.green, light.blue }, pos );
            }
        }
        for ( const Flash & flash : flashes ) {
            const float progress = static_cast<float>( flash.time / flash.duration );
            lights.push_back( { flash.x, flash.y, flash.radius, flash.color * ( ( 1 - progress ) * ( 1 - progress ) ), nullptr } );
        }

        for ( const Bomb & bomb : bombs ) {
            const float pulse = 0.6F + 0.4F * std::sin( static_cast<float>( time ) * ( bomb.turns <= 1 ? 0.03F : 0.014F ) );
            lights.push_back( { getCenterX( bomb.pos ), getCenterY( bomb.pos ), 85, Rgb{ 1.0F, 0.32F, 0.12F } * pulse, nullptr } );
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

        const GroundLook & look = getLook();
        const float radius = static_cast<float>( ( torchRadius + 0.9 ) * tileSize * ( 1.0 + ( flicker - 1.0 ) * 0.3 ) );
        const ShadowMap torchMap = makeShadowMap( torchLightX, torchLightY, radius + 1 );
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

                Rgb light = look.explored * ( explored * explored ) + ( look.visible + look.explored * -1.0F ) * ( visible * explored );
                // Even the darkness has a weak direction of light to keep the relief visible.
                float directionX = -0.10F;
                float directionY = -0.14F;

                const float dx = torchLightX - static_cast<float>( x );
                const float dy = torchLightY - static_cast<float>( y );
                const float distance = std::sqrt( dx * dx + dy * dy );
                const float relative = distance / radius;
                if ( relative < 1.0F && explored > 0.01F ) {
                    const float shadow = getShadow( torchMap, static_cast<float>( x ), static_cast<float>( y ) );
                    // A bright core and a wide smooth pool of light around it.
                    const float falloff = ( 1 - relative * relative ) * ( 0.80F + 0.30F * std::exp( -distance * distance / 12000.0F ) );
                    const Rgb color = relative < 0.45F ? mix( look.torchNear, look.torchMiddle, relative / 0.45F )
                                                       : mix( look.torchMiddle, look.torchFar, ( relative - 0.45F ) / 0.55F );
                    const float value = falloff * shadow * explored * power;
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
                        const int32_t column = ( left >> lightShift ) + i - mask.firstColumn;
                        const int32_t row = ( top >> lightShift ) + j - mask.firstRow;
                        if ( column < 0 || row < 0 || column >= mask.columns || row >= mask.rows ) {
                            continue;
                        }
                        value *= mask.values[static_cast<size_t>( row ) * static_cast<size_t>( mask.columns ) + static_cast<size_t>( column )];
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
            // Several lights together must not burn out the picture.
            const float strongest = std::max( { lightRed[i], lightGreen[i], lightBlue[i], 0.1F } );
            if ( strongest > 1.3F ) {
                const float limit = ( 1.3F + ( strongest - 1.3F ) * 0.5F ) / strongest;
                lightRed[i] *= limit;
                lightGreen[i] *= limit;
                lightBlue[i] *= limit;
            }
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

    Color View::Data::addFog( const Color color, const float x, const float y, const float part ) const
    {
        const float column = x / static_cast<float>( fogStep ) - static_cast<float>( left >> fogShift );
        const float row = y / static_cast<float>( fogStep ) - static_cast<float>( top >> fogShift );
        if ( column < 0 || row < 0 || column >= static_cast<float>( fogColumns - 1 ) || row >= static_cast<float>( fogRows - 1 ) ) {
            return color;
        }

        // The same smooth fog as on the floor.
        const size_t index = static_cast<size_t>( row ) * static_cast<size_t>( fogColumns ) + static_cast<size_t>( column );
        const size_t lower = index + static_cast<size_t>( fogColumns );
        const float partX = column - std::floor( column );
        const float partY = row - std::floor( row );
        const auto get = [index, lower, partX, partY]( const std::vector<float> & values ) {
            const float first = values[index] + ( values[index + 1] - values[index] ) * partX;
            const float second = values[lower] + ( values[lower + 1] - values[lower] ) * partX;
            return first + ( second - first ) * partY;
        };

        const float opacity = 1 - get( fogClear );
        if ( opacity < 0.004F ) {
            return color;
        }
        // Nobody disappears in the fog completely.
        const float power = std::min( part, 0.75F / opacity );
        const float clear = 1 - opacity * power;
        return ( color & 0xFF000000U )
               | ( toColor( { static_cast<float>( getRed( color ) ) * clear + get( fogRed ) * power, static_cast<float>( getGreen( color ) ) * clear + get( fogGreen ) * power,
                              static_cast<float>( getBlue( color ) ) * clear + get( fogBlue ) * power } )
                   & 0xFFFFFFU );
    }

    // ---------------------------------------------------------------- Fog

    void View::Data::pushFog( const float x, const float y, const float radius, const float power )
    {
        const int32_t columns = ( width * tileSize ) >> lightShift;
        const int32_t rows = ( height * tileSize ) >> lightShift;
        const float step = static_cast<float>( lightStep );
        const int32_t firstColumn = std::max( static_cast<int32_t>( ( x - radius ) / step ), 0 );
        const int32_t firstRow = std::max( static_cast<int32_t>( ( y - radius ) / step ), 0 );
        const int32_t lastColumn = std::min( static_cast<int32_t>( ( x + radius ) / step ) + 1, columns - 1 );
        const int32_t lastRow = std::min( static_cast<int32_t>( ( y + radius ) / step ) + 1, rows - 1 );

        for ( int32_t row = firstRow; row <= lastRow; ++row ) {
            for ( int32_t column = firstColumn; column <= lastColumn; ++column ) {
                const float dx = ( static_cast<float>( column ) * step - x ) / radius;
                const float dy = ( static_cast<float>( row ) * step - y ) / radius;
                const float inside = 1 - dx * dx - dy * dy;
                if ( inside > 0 ) {
                    float & value = fogWake[static_cast<size_t>( row ) * static_cast<size_t>( columns ) + static_cast<size_t>( column )];
                    value = std::max( value, std::min( inside * 1.5F, 1.0F ) * power );
                }
            }
        }
    }

    void View::Data::updateFog( const double deltaTime )
    {
        const GroundLook & look = getLook();

        // The fog comes back.
        const float decay = static_cast<float>( std::exp( -deltaTime / 1500 ) );
        for ( float & value : fogWake ) {
            value *= decay;
        }
        for ( const Visual & visual : visuals ) {
            if ( visual.deathTime < 0 && !visual.actor.isGhost ) {
                // Only a bit, otherwise they would always stand in a hole without fog.
                pushFog( visual.x, visual.y + 10, 26.0F, 0.18F );
            }
        }
        for ( const Wave & wave : waves ) {
            if ( wave.time >= 0 ) {
                pushFog( wave.x, wave.y, std::max( wave.radius * static_cast<float>( wave.time / wave.duration ), 10.0F ) * 1.2F, 1.0F );
            }
        }

        fogColumns = scene.width / fogStep + 3;
        fogRows = scene.height / fogStep + 3;
        const size_t count = static_cast<size_t>( fogColumns ) * static_cast<size_t>( fogRows );
        fogDensity.resize( count );
        fogRed.resize( count );
        fogGreen.resize( count );
        fogBlue.resize( count );
        fogClear.resize( count );

        const int32_t firstX = ( left >> fogShift ) * fogStep;
        const int32_t firstY = ( top >> fogShift ) * fogStep;
        const float seconds = static_cast<float>( std::fmod( time / 1000, 4096.0 ) );
        const int32_t wakeColumns = ( width * tileSize ) >> lightShift;
        const int32_t wakeRows = ( height * tileSize ) >> lightShift;

        // Clouds bend each other, so they do not look like a moving picture.
        runParallel( fogRows, [this, &look, firstX, firstY, seconds, wakeColumns, wakeRows]( const int32_t row ) {
            const float cell = 32 / look.fogSize;
            const int32_t artY = firstY + row * fogStep;
            const float y = static_cast<float>( artY );
            float * density = fogDensity.data() + static_cast<ptrdiff_t>( row ) * fogColumns;
            for ( int32_t column = 0; column < fogColumns; ++column ) {
                const int32_t artX = firstX + column * fogStep;
                density[column] = 0;
                if ( artX < 0 || artY < 0 || artX >= width * tileSize || artY >= height * tileSize ) {
                    continue;
                }
                const float x = static_cast<float>( artX );
                const float bendX = ground.getCloud( x * cell * 0.5F + seconds * 0.31F, y * cell * 0.5F - seconds * 0.20F );
                const float bendY = ground.getCloud( x * cell * 0.5F - seconds * 0.27F + 90, y * cell * 0.5F + 40 );
                const float big = ground.getCloud( ( x - seconds * look.fogSpeedX ) * cell + bendX * 34, ( y - seconds * look.fogSpeedY ) * cell + bendY * 34 );
                const float small = ground.getCloud( ( x - seconds * look.fogSpeedX * 1.8F ) * cell * 2.3F + bendY * 20,
                                                     ( y - seconds * look.fogSpeedY * 1.6F ) * cell * 2.3F + 70 );
                float value = std::clamp( ( big * 0.68F + small * 0.32F - 0.36F ) / 0.34F, 0.0F, 1.0F );
                value = value * value * ( 3 - 2 * value );

                // The fog is low: there is less of it above walls.
                const Pos pos{ artX / tileSize, std::min( ( artY + wallLift ) / tileSize, height - 1 ) };
                if ( isWallType( getType( pos ) ) ) {
                    value *= 0.4F;
                }
                const size_t node = static_cast<size_t>( std::min( artY >> lightShift, wakeRows - 1 ) ) * static_cast<size_t>( wakeColumns )
                                    + static_cast<size_t>( std::min( artX >> lightShift, wakeColumns - 1 ) );
                density[column] = value * ( 1 - fogWake[node] );
            }
        } );

        // The side of a cloud which looks to the light is brighter.
        runParallel( fogRows, [this, &look, firstX, firstY]( const int32_t row ) {
            const size_t start = static_cast<size_t>( row ) * static_cast<size_t>( fogColumns );
            const size_t above = static_cast<size_t>( std::max( row - 1, 0 ) ) * static_cast<size_t>( fogColumns );
            const size_t below = static_cast<size_t>( std::min( row + 1, fogRows - 1 ) ) * static_cast<size_t>( fogColumns );
            const float y = static_cast<float>( firstY + row * fogStep );
            const int32_t nodeRow = std::clamp( ( ( firstY + row * fogStep ) >> lightShift ) - ( top >> lightShift ), 0, nodeRows - 1 );

            for ( int32_t column = 0; column < fogColumns; ++column ) {
                const size_t place = static_cast<size_t>( column );
                const size_t index = start + place;
                const size_t before = place > 0 ? place - 1 : 0;
                const size_t after = std::min( place + 1, static_cast<size_t>( fogColumns ) - 1 );
                const int32_t artX = firstX + column * fogStep;
                const int32_t nodeColumn = std::clamp( ( artX >> lightShift ) - ( left >> lightShift ), 0, nodeColumns - 1 );
                const size_t node = static_cast<size_t>( nodeRow ) * static_cast<size_t>( nodeColumns ) + static_cast<size_t>( nodeColumn );

                const Rgb light = getLight( static_cast<float>( artX ), y );
                const float slope = ( fogDensity[start + after] - fogDensity[start + before] ) * lightX[node]
                                    + ( fogDensity[below + place] - fogDensity[above + place] ) * lightY[node];
                const float side = std::clamp( 1 - slope * 1.9F, 0.5F, 1.8F ) * 0.74F;
                const float glow = look.fogGlow * nodeExploration[node];
                const float opacity = fogDensity[index] * look.fogDensity;
                fogRed[index] = look.fog.r * ( light.r * side + glow ) * opacity;
                fogGreen[index] = look.fog.g * ( light.g * side + glow ) * opacity;
                fogBlue[index] = look.fog.b * ( light.b * side + glow ) * opacity;
                fogClear[index] = 1 - opacity;
            }
        } );
    }

    // ---------------------------------------------------------------- Drawing

    void View::Data::prepareTiles()
    {
        const int32_t lookId = getGroundLookId( world.depth );
        if ( ground.getLookId() != lookId || ground.getScale() != scale ) {
            ground.setup( lookId, scale );
            for ( std::unique_ptr<GroundTile> & tile : groundTiles ) {
                tile.reset();
            }
        }

        ++frameNumber;

        const auto getTile = []( const int32_t value ) { return value >= 0 ? value / tileSize : ( value + 1 ) / tileSize - 1; };
        const int32_t firstX = getTile( left );
        const int32_t firstY = getTile( top );
        const int32_t lastX = getTile( left + scene.width - 1 );
        const int32_t lastY = getTile( top + scene.height - 1 );

        // Several more tiles will be visible soon. They are prepared one by one.
        constexpr int32_t margin{ 2 };
        int32_t budget = 6;
        std::vector<Pos> list;

        for ( int32_t y = std::max( firstY - margin, 0 ); y <= std::min( lastY + margin, height - 1 ); ++y ) {
            for ( int32_t x = std::max( firstX - margin, 0 ); x <= std::min( lastX + margin, width - 1 ); ++x ) {
                const size_t index = getIndex( { x, y } );
                std::unique_ptr<GroundTile> & tile = groundTiles[index];
                if ( tile == nullptr || isGroundReady[index] == 0 ) {
                    const bool isNeeded = x >= firstX && y >= firstY && x <= lastX && y <= lastY && cells[index].isExplored;
                    if ( !isNeeded && ( budget <= 0 || cells[index].type == TileType::NOTHING ) ) {
                        continue;
                    }
                    if ( !isNeeded ) {
                        --budget;
                    }
                    if ( isGroundReady[index] == 0 ) {
                        prepareTile( { x, y } );
                    }
                    if ( tile == nullptr ) {
                        tile = std::make_unique<GroundTile>();
                    }
                    list.push_back( { x, y } );
                }
                tile->lastFrame = frameNumber;
            }
        }

        const std::function<TileType( const Pos & )> getTileType = [this]( const Pos & pos ) { return getType( pos ); };
        runParallel( static_cast<int32_t>( list.size() ), [this, &list, &getTileType]( const int32_t number ) {
            const Pos & pos = list[static_cast<size_t>( number )];
            ground.bake( pos, getTileType, *groundTiles[getIndex( pos )] );
        } );

        // Tiles are big, so those which are far away are forgotten.
        for ( std::unique_ptr<GroundTile> & tile : groundTiles ) {
            if ( tile != nullptr && frameNumber - tile->lastFrame > 400 ) {
                tile.reset();
            }
        }
    }

    void View::Data::drawTiles()
    {
        std::fill( scene.pixels.begin(), scene.pixels.end(), 0U );
        std::fill( haze.pixels.begin(), haze.pixels.end(), 0U );

        const auto getTile = []( const int32_t value ) { return value >= 0 ? value / tileSize : ( value + 1 ) / tileSize - 1; };
        const int32_t firstX = std::max( getTile( left ), 0 );
        const int32_t firstY = std::max( getTile( top ), 0 );
        const int32_t lastX = std::min( getTile( left + scene.width - 1 ), width - 1 );
        const int32_t lastY = std::min( getTile( top + scene.height - 1 ), height - 1 );

        for ( int32_t y = firstY; y <= lastY; ++y ) {
            for ( int32_t x = firstX; x <= lastX; ++x ) {
                const size_t index = getIndex( { x, y } );
                const Cell & cell = cells[index];
                if ( !cell.isExplored ) {
                    continue;
                }

                if ( cell.type == TileType::SPIKES ) {
                    drawSpikes( x, y );
                }
                if ( cell.poison > 0 ) {
                    drawPuddle( { x, y }, makeColor( 86, 150, 36 ), makeColor( 170, 230, 80 ), 21 );
                }
                if ( cell.ice > 0 ) {
                    drawPuddle( { x, y }, makeColor( 150, 212, 236 ), makeColor( 236, 250, 255 ), 22 );
                }
            }
        }
    }

    // Poison or ice on the floor.
    void View::Data::drawPuddle( const Pos & pos, const Color color, const Color border, const int32_t seed )
    {
        const Rgb light = getLight( getCenterX( pos ), getCenterY( pos ) );
        const auto getLit = [&light]( const Color source ) {
            return toColor( { static_cast<float>( getRed( source ) ) * light.r, static_cast<float>( getGreen( source ) ) * light.g,
                              static_cast<float>( getBlue( source ) ) * light.b } );
        };
        const Color inside = getLit( color );
        const Color edge = getLit( border );
        const float phase = static_cast<float>( time ) * 0.0011F;

        for ( int32_t y = 0; y < tileSize; ++y ) {
            for ( int32_t x = 0; x < tileSize; ++x ) {
                const int32_t artX = pos.x * tileSize + x;
                const int32_t artY = pos.y * tileSize + y;
                if ( !haze.isInside( artX - left, artY - top ) ) {
                    continue;
                }
                const float noise = getSmoothNoise( static_cast<float>( artX ) / 9 + phase, static_cast<float>( artY ) / 9, 4096, seed ) * 0.6F
                                    + getSmoothNoise( static_cast<float>( artX ) / 4, static_cast<float>( artY ) / 4 - phase, 4096, seed + 1 ) * 0.4F;
                const float dx = static_cast<float>( x ) - 23.5F;
                const float dy = static_cast<float>( y ) - 23.5F;
                const float distance = 25.0F - std::max( { std::fabs( dx ), std::fabs( dy ), std::hypot( dx, dy ) * 0.82F } ) - noise * 7;
                if ( distance <= 0 ) {
                    continue;
                }
                Color & target = haze.at( artX - left, artY - top );
                cover( target, inside, static_cast<uint32_t>( std::min( distance * 40, 90 + noise * 70 ) ) );
                if ( distance < 2.6F || std::fabs( noise - 0.5F ) < 0.035F ) {
                    cover( target, edge, 80 );
                }
            }
        }
    }

    void View::Data::drawSpikes( const int32_t tileX, const int32_t tileY )
    {
        const float power = spikes[getIndex( { tileX, tileY } )];
        const bool isPermanent = cells[getIndex( { tileX, tileY } )].variant == 0;

        const Rgb light = getLight( getCenterX( { tileX, tileY } ), getCenterY( { tileX, tileY } ) );

        for ( int32_t i = 0; i < 9; ++i ) {
            const int32_t x = tileX * tileSize + 10 + ( i % 3 ) * 14 - left;
            const int32_t y = tileY * tileSize + 11 + ( i / 3 ) * 14 - top;
            const int32_t length = 2 + static_cast<int32_t>( power * 13 );
            for ( int32_t dy = 0; dy < length; ++dy ) {
                // Sharp iron cones.
                const int32_t half = dy * 4 / std::max( length, 8 );
                for ( int32_t dx = -half; dx <= half; ++dx ) {
                    if ( !scene.isInside( x + dx, y - length + 2 + dy ) ) {
                        continue;
                    }
                    Color color = dx < 0 ? makeColor( 138, 158, 196 ) : ( dx == 0 && half > 0 ? makeColor( 96, 112, 144 ) : makeColor( 40, 46, 66 ) );
                    if ( half == 0 ) {
                        color = makeColor( 176, 196, 230 );
                    }
                    if ( power > 0.5F && isPermanent && dy < length / 2 && getHash( i, tileX, tileY ) % 4 == 0 && getNoise( i, dy + dx, tileX ) > 0.25F ) {
                        color = dx < 0 ? makeColor( 176, 26, 20 ) : makeColor( 92, 10, 12 );
                    }
                    color = toColor( { static_cast<float>( getRed( color ) ) * light.r, static_cast<float>( getGreen( color ) ) * light.g,
                                       static_cast<float>( getBlue( color ) ) * light.b } );
                    scene.at( x + dx, y - length + 2 + dy )
                        = addFog( color, static_cast<float>( left + x + dx ), static_cast<float>( top + y + 2 + dy - length ), 0.85F );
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
        const float torch = static_cast<float>( ( torchRadius + 0.9 ) * tileSize );

        const auto addShadow = [this]( const float centerX, const float centerY, const float radiusX, const float radiusY, const float directionX, const float directionY,
                                       const float length, const float power ) {
            const float reach = length + radiusX + 2;
            const int32_t fromX = std::max( static_cast<int32_t>( centerX - reach ) - left, 0 );
            const int32_t toX = std::min( static_cast<int32_t>( centerX + reach ) - left, scene.width - 1 );
            const int32_t fromY = std::max( static_cast<int32_t>( centerY - reach ) - top, 0 );
            const int32_t toY = std::min( static_cast<int32_t>( centerY + reach ) - top, scene.height - 1 );

            for ( int32_t y = fromY; y <= toY; ++y ) {
                Color * row = haze.getRow( y );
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
                        coverByShadow( row[x], static_cast<uint32_t>( ( 1 - value ) * 256 ) );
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
            const float dx = visual.x - torchLightX;
            const float dy = visual.y - torchLightY;
            const float distance = std::max( std::hypot( dx, dy ), 1.0F );
            const float footY = visual.y + 13;

            if ( visual.actor.id == heroId ) {
                // It slides smoothly from one side to another when the hero turns around.
                addShadow( visual.x, footY, size, size * 0.42F, dx < 0 ? -1.0F : 1.0F, 0, std::min( std::fabs( dx ) * 0.5F, 12.0F ), 0.5F );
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

        // The mark is being filled from the middle until the blow, a negative progress means that nobody knows this moment.
        const auto mark = [this]( const Pos & pos, const Color color, const Color border, const uint32_t inside, const uint32_t outside, const float progress = -1 ) {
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
                            cover( pixel, border, isCorner ? 256 : outside );
                        }
                    }
                    else {
                        const uint32_t edge = distance < 10 ? static_cast<uint32_t>( ( 10 - distance ) * 7 ) : 0;
                        // Thin stripes look like a warning sign.
                        const uint32_t stripe = ( x + y ) % 8 < 3 ? 26 : 0;
                        const float away = static_cast<float>( tileSize / 2 - distance ) - progress * static_cast<float>( tileSize / 2 );
                        const uint32_t filled = progress >= 0 && away <= 0 ? ( away > -1.5F ? 130U : 62U ) : 0U;
                        // The mark must be visible even on a red floor, so the floor loses its own color.
                        const int32_t grey = ( getRed( pixel ) + getGreen( pixel ) + getBlue( pixel ) ) / 5;
                        cover( pixel, makeColor( grey, grey, grey ), 170 );
                        cover( pixel, color, std::min( inside + edge + stripe + filled, 220U ) );
                    }
                }
            }
        };

        if ( isSynchronized || turnDuration > 0 ) {
            std::vector<Pos> marked;
            for ( const Visual & visual : visuals ) {
                const Intent & intent = visual.actor.intent;
                if ( visual.deathTime >= 0 || visual.actor.id == heroId || ( intent.type != IntentType::ATTACK && intent.type != IntentType::SPECIAL )
                     || !World::isHostile( visual.actor ) ) {
                    continue;
                }

                // In the real time tiles are filled up until the blow.
                const double windupTime = turnDuration * std::max( visual.actor.delayLength, 1 ) / clockGroupCount;
                const float progress = turnDuration > 0 ? static_cast<float>( std::min( ( time - visual.intentTime ) / windupTime, 1.0 ) ) : -1.0F;

                for ( const Pos & pos : intent.tiles ) {
                    if ( std::find( marked.begin(), marked.end(), pos ) != marked.end() ) {
                        continue;
                    }
                    marked.push_back( pos );

                    if ( intent.type == IntentType::ATTACK ) {
                        mark( pos, makeColor( 210, 24, 16 ), makeColor( 255, static_cast<int32_t>( 90 + wave * 110 ), 60 ), static_cast<uint32_t>( 46 + wave * 66 ),
                              static_cast<uint32_t>( 110 + wave * 90 ), progress );
                    }
                    else {
                        mark( pos, makeColor( 120, 50, 190 ), makeColor( 200, 140, 255 ), static_cast<uint32_t>( 30 + wave * 44 ),
                              static_cast<uint32_t>( 90 + wave * 80 ), progress );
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

    void View::Data::drawGlow( const float x, const float y, const float radius, const Color color, const uint32_t power )
    {
        const int32_t size = static_cast<int32_t>( radius );
        const int32_t centerX = static_cast<int32_t>( std::lround( x ) ) - left;
        const int32_t centerY = static_cast<int32_t>( std::lround( y ) ) - top;
        const float squaredRadius = radius * radius;

        for ( int32_t dy = std::max( -size, -centerY ); dy <= std::min( size, scene.height - 1 - centerY ); ++dy ) {
            Color * row = haze.getRow( centerY + dy );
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
                    // Several tongues of flame of different height, the closest ones are the last.
                    const float size = cell.fire == 1 ? 0.6F : 1.0F;
                    const float phase = static_cast<float>( hash % 628 ) / 100.0F;
                    drawGlow( getCenterX( pos ), getCenterY( pos ), 56, makeColor( 255, 120, 30 ), static_cast<uint32_t>( 90 * power ) );
                    drawTorchFlame( getCenterX( pos ) - 11, getCenterY( pos ) + 4, 27 * size, phase, power );
                    drawTorchFlame( getCenterX( pos ) + 9, getCenterY( pos ) + 6, 34 * size, phase + 2.1F, power );
                    drawTorchFlame( getCenterX( pos ) - 3, getCenterY( pos ) + 13, 40 * size, phase + 4.4F, power );
                    drawTorchFlame( getCenterX( pos ) - 15, getCenterY( pos ) + 17, 22 * size, phase + 1.2F, power );
                    drawTorchFlame( getCenterX( pos ) + 14, getCenterY( pos ) + 18, 26 * size, phase + 3.3F, power );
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
                    drawTorchFlame( torchX, torchY + 1, 25, static_cast<float>( hash % 628 ) / 100.0F, power );
                }
            }
        }

        for ( const Fixture & fixture : fixtures ) {
            if ( !isVisible( fixture.pos ) ) {
                continue;
            }

            const float x = getCenterX( fixture.pos );
            const float y = getCenterY( fixture.pos );
            const uint32_t pulse = static_cast<uint32_t>( 90 + 20 * std::sin( static_cast<float>( time ) * 0.0038F ) );

            switch ( fixture.type ) {
            case FixtureType::IDOL:
                drawGlow( x, y - 8, 46, makeColor( 255, 200, 60 ), pulse );
                break;
            case FixtureType::STATUE:
                drawGlow( x, y, 50, makeColor( 220, 40, 40 ), pulse );
                break;
            case FixtureType::SCROLL:
                drawGlow( x, y - 8, 42, getScrollColor( fixture.value ), pulse );
                break;
            case FixtureType::FORGE:
                drawGlow( x, y + 4, 60, makeColor( 255, 120, 30 ), pulse );
                drawTorchFlame( x - 10, y + 20, 22, 0.4F, 1 );
                drawTorchFlame( x + 10, y + 20, 24, 2.6F, 1 );
                drawTorchFlame( x, y + 22, 28, 4.9F, 1 );
                break;
            default:
                break;
            }
        }

        for ( const Pickup & pickup : pickups ) {
            if ( !isVisible( pickup.pos ) ) {
                continue;
            }

            const float x = getCenterX( pickup.pos );
            const float y = getCenterY( pickup.pos );

            switch ( pickup.type ) {
            case PickupType::CHEST:
                if ( pickup.value == 2 ) {
                    drawGlow( x, y, 48 + 6 * std::sin( static_cast<float>( time ) * 0.004F ), makeColor( 230, 20, 30 ), 170 );
                }
                break;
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
                            const Color stone = getWallColor( static_cast<int32_t>( x ) + dx, 12 + dy );
                            const Rgb light = getLight( x + static_cast<float>( dx ), y + 10 );
                            const float power
                                = dy == 0 ? 1.7F : ( dy == 4 || dy == 12 || std::abs( dx ) == half ? 0.45F : 1.1F - 0.02F * static_cast<float>( dx + half ) );
                            const Color color = toColor( { static_cast<float>( getRed( stone ) ) * light.r * power, static_cast<float>( getGreen( stone ) ) * light.g * power,
                                                           static_cast<float>( getBlue( stone ) ) * light.b * power } );
                            scene.at( sceneX, sceneY ) = addFog( color, x + static_cast<float>( dx ), y + 5 + static_cast<float>( dy ), 1.0F );
                        }
                    }
                }

                const float pulse = 1 + 0.12F * std::sin( static_cast<float>( time ) * 0.0038F );
                drawGlow( x, y - 12, 40 * pulse, getRarityColor( getItem( pickup.itemId ).rarity ), static_cast<uint32_t>( 96 * pulse ) );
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
            if ( wave.time < 0 ) {
                continue;
            }
            const float progress = static_cast<float>( wave.time / wave.duration );
            const float radius = wave.radius * ( 1 - ( 1 - progress ) * ( 1 - progress ) );
            const float thickness = 5 + 9 * ( 1 - progress );
            const int32_t size = static_cast<int32_t>( radius + thickness );
            const int32_t centerX = static_cast<int32_t>( wave.x ) - left;
            const int32_t centerY = static_cast<int32_t>( wave.y ) - top;
            const float power = ( 1 - progress ) * 210;
            for ( int32_t dy = std::max( -size, -centerY ); dy <= std::min( size, scene.height - 1 - centerY ); ++dy ) {
                Color * row = haze.getRow( centerY + dy );
                for ( int32_t dx = std::max( -size, -centerX ); dx <= std::min( size, scene.width - 1 - centerX ); ++dx ) {
                    const float difference = std::fabs( std::sqrt( static_cast<float>( dx * dx + dy * dy ) ) - radius );
                    if ( difference < thickness ) {
                        row[centerX + dx] = addLight( row[centerX + dx], wave.color, static_cast<uint32_t>( ( 1 - difference / thickness ) * power ) );
                    }
                }
            }
        }

        for ( const Flight & flight : flights ) {
            if ( flight.time < 0 ) {
                continue;
            }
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

        for ( const ShotVisual & visual : shotVisuals ) {
            drawGlow( visual.x, visual.y - shotHeight, 26, makeColor( 255, 70, 40 ), 130 );
        }

        for ( const Bolt & bolt : bolts ) {
            if ( bolt.time < 0 ) {
                continue;
            }
            const float power = static_cast<float>( 1 - bolt.time / bolt.duration );
            for ( const fheroes2::Point & point : bolt.points ) {
                drawGlow( static_cast<float>( point.x ), static_cast<float>( point.y ), 44, bolt.color, static_cast<uint32_t>( 160 * power ) );
            }
        }

        if ( const Visual * hero = getVisual( heroId ); hero != nullptr && hero->deathTime < 0 ) {
            for ( const Color aura : auras ) {
                drawGlow( hero->x, hero->y + 8, 40, aura, 90 );
            }
        }

        if ( torchPower > 0.45 && world.state != RunState::DEAD ) {
            drawGlow( flameX, flameY - flameZ - 10, 76, makeColor( 255, 140, 50 ), static_cast<uint32_t>( 74 * flicker * torchPower ) );
            // The magic which holds it in the air.
            drawGlow( flameX, flameY - flameZ + 4, 30, makeColor( 150, 80, 255 ), static_cast<uint32_t>( ( 74 + 22 * std::sin( time * 0.0044 ) ) * torchPower ) );
        }
    }

    // ---------------------------------------------------------------- All layers together

    void View::Data::drawBackground()
    {
        background.resize( static_cast<size_t>( outputWidth ) * static_cast<size_t>( outputHeight ) );
        for ( size_t i = roundingNoise.size(); i < static_cast<size_t>( outputWidth ) + noiseShiftCount; ++i ) {
            roundingNoise.push_back( getNoise( static_cast<int32_t>( i ), 1, 78 ) );
        }

        constexpr int32_t rowsInTask{ 16 };
        runParallel( ( outputHeight + rowsInTask - 1 ) / rowsInTask, [this]( const int32_t number ) {
            for ( int32_t y = number * rowsInTask; y < std::min( ( number + 1 ) * rowsInTask, outputHeight ); ++y ) {
                drawBackgroundRow( y );
                const size_t start = static_cast<size_t>( y ) * static_cast<size_t>( outputWidth );
                std::memcpy( output + start, background.data() + start, static_cast<size_t>( outputWidth ) * sizeof( Color ) );
            }
        } );
    }

    // Loops below are simple and work with arrays, because this is what compilers need for vector instructions.
    void View::Data::drawBackgroundRow( const int32_t screenY )
    {
        const size_t rowWidth = static_cast<size_t>( outputWidth );
        Color * out = background.data() + static_cast<size_t>( screenY ) * rowWidth;

        // Pixels of the floor in the resolution of the screen.
        const int32_t size = tileSize * scale;
        const int32_t groundX = -originX;
        const int32_t groundY = screenY - originY;
        if ( groundY < 0 || groundY >= height * size ) {
            std::fill_n( out, rowWidth, opaque );
            return;
        }

        enum Channel : size_t
        {
            LIGHT_RED,
            LIGHT_GREEN,
            LIGHT_BLUE,
            LIGHT_X,
            LIGHT_Y,
            FOG_RED,
            FOG_GREEN,
            FOG_BLUE,
            FOG_CLEAR,
            CHANNEL_COUNT
        };

        thread_local std::array<std::vector<float>, CHANNEL_COUNT> channels;
        thread_local std::array<std::vector<float>, 3> results;
        thread_local std::array<std::vector<float>, 4> hazes;
        thread_local std::vector<uint32_t> colors;
        thread_local std::vector<uint32_t> shapes;
        for ( std::vector<float> & channel : channels ) {
            channel.resize( rowWidth );
        }
        for ( std::vector<float> & result : results ) {
            result.resize( rowWidth );
        }
        colors.resize( static_cast<size_t>( size ) );
        shapes.resize( static_cast<size_t>( size ) );

        // Values between nodes.
        const auto expand = [this, rowWidth, groundX, groundY]( const std::vector<float> & nodes, const int32_t columns, const int32_t shift, float * target ) {
            const int32_t step = scale << shift;
            const int32_t offsetX = groundX - ( left >> shift ) * step;
            const int32_t offsetY = groundY - ( top >> shift ) * step;
            const int32_t row = offsetY / step;
            const float partY = ( static_cast<float>( offsetY - row * step ) + 0.5F ) / static_cast<float>( step );
            const float * upper = nodes.data() + static_cast<ptrdiff_t>( row ) * columns + offsetX / step;
            const float * lower = upper + columns;

            int32_t inside = offsetX % step;
            float from = upper[0] + ( lower[0] - upper[0] ) * partY;
            for ( size_t x = 0; x < rowWidth; ) {
                ++upper;
                ++lower;
                const float to = upper[0] + ( lower[0] - upper[0] ) * partY;
                const float change = ( to - from ) / static_cast<float>( step );
                const int32_t count = std::min( step - inside, static_cast<int32_t>( rowWidth - x ) );
                const float first = from + change * ( static_cast<float>( inside ) + 0.5F );
                for ( int32_t i = 0; i < count; ++i ) {
                    target[x + static_cast<size_t>( i )] = first + change * static_cast<float>( i );
                }
                x += static_cast<size_t>( count );
                inside = 0;
                from = to;
            }
        };
        expand( lightRed, nodeColumns, lightShift, channels[LIGHT_RED].data() );
        expand( lightGreen, nodeColumns, lightShift, channels[LIGHT_GREEN].data() );
        expand( lightBlue, nodeColumns, lightShift, channels[LIGHT_BLUE].data() );
        expand( lightX, nodeColumns, lightShift, channels[LIGHT_X].data() );
        expand( lightY, nodeColumns, lightShift, channels[LIGHT_Y].data() );
        expand( fogRed, fogColumns, fogShift, channels[FOG_RED].data() );
        expand( fogGreen, fogColumns, fogShift, channels[FOG_GREEN].data() );
        expand( fogBlue, fogColumns, fogShift, channels[FOG_BLUE].data() );
        expand( fogClear, fogColumns, fogShift, channels[FOG_CLEAR].data() );

        // The smooth layer. Its pixels are bigger, so the values between their centers are needed.
        const int32_t artY = groundY / scale;
        const auto getUsedPart = []( const Surface & surface, const int32_t row, int32_t & first, int32_t & last ) {
            const Color * pixels = surface.getRow( row );
            for ( int32_t x = 0; x < std::min( first, surface.width ); ++x ) {
                if ( pixels[x] != 0 ) {
                    first = x;
                    break;
                }
            }
            for ( int32_t x = surface.width - 1; x > last; --x ) {
                if ( pixels[x] != 0 ) {
                    last = x;
                    break;
                }
            }
        };

        const float hazeY = ( static_cast<float>( groundY ) + 0.5F ) / static_cast<float>( scale ) - 0.5F - static_cast<float>( top );
        const int32_t upperHaze = std::clamp( static_cast<int32_t>( std::floor( hazeY ) ), 0, haze.height - 1 );
        const int32_t lowerHaze = std::min( upperHaze + 1, haze.height - 1 );
        const float hazePart = std::clamp( hazeY - static_cast<float>( upperHaze ), 0.0F, 1.0F );
        int32_t firstHaze = haze.width;
        int32_t lastHaze = -1;
        getUsedPart( haze, upperHaze, firstHaze, lastHaze );
        getUsedPart( haze, lowerHaze, firstHaze, lastHaze );
        if ( firstHaze <= lastHaze ) {
            firstHaze = std::max( firstHaze - 1, 0 );
            lastHaze = std::min( lastHaze + 1, haze.width - 1 );
            const Color * upper = haze.getRow( upperHaze );
            const Color * lower = haze.getRow( lowerHaze );
            for ( size_t channel = 0; channel < hazes.size(); ++channel ) {
                hazes[channel].resize( static_cast<size_t>( haze.width ) );
                float * target = hazes[channel].data();
                const uint32_t shift = 24U - 8U * static_cast<uint32_t>( channel );
                for ( int32_t x = firstHaze; x <= lastHaze; ++x ) {
                    const float from = static_cast<float>( ( upper[x] >> shift ) & 255U );
                    const float to = static_cast<float>( ( lower[x] >> shift ) & 255U );
                    target[x] = from + ( to - from ) * hazePart;
                }
            }
        }

        // Every row takes its own part of the same random values.
        const size_t noiseShift = getHash( screenY, 5, 77 ) % noiseShiftCount;

        const int32_t tileY = groundY / size;
        const int32_t inTileY = groundY - tileY * size;
        const Color * decalRow = decals.getRow( artY );
        const float moment = static_cast<float>( std::fmod( time, 4096000.0 ) );

        for ( int32_t x = 0; x < outputWidth; ) {
            const int32_t place = groundX + x;
            const int32_t tileX = place >= 0 ? place / size : ( place + 1 ) / size - 1;
            const int32_t inTileX = place - tileX * size;
            const int32_t count = std::min( size - inTileX, outputWidth - x );
            const GroundTile * tile = tileX >= 0 && tileX < width ? groundTiles[getIndex( { tileX, tileY } )].get() : nullptr;

            const size_t start = static_cast<size_t>( x );
            x += count;

            // Most of the floor is usually unknown.
            bool isDark = tile == nullptr || tile->pixels.width != size;
            if ( !isDark ) {
                float brightness = 0;
                for ( int32_t i = 0; i < count; i += scale * 2 ) {
                    const size_t index = start + static_cast<size_t>( i );
                    brightness += channels[LIGHT_RED][index] + channels[LIGHT_GREEN][index] + channels[LIGHT_BLUE][index];
                }
                isDark = brightness < 0.004F;
            }
            if ( isDark ) {
                std::fill_n( out + start, count, opaque );
                continue;
            }

            const size_t source = tile->pixels.getIndex( inTileX, inTileY );
            const size_t length = static_cast<size_t>( count );
            std::copy_n( tile->pixels.colors.data() + source, length, colors.data() );
            std::copy_n( tile->pixels.shapes.data() + source, length, shapes.data() );

            if ( tile->isAnimated ) {
                ground.animate( colors.data(), shapes.data(), count, { place, groundY }, { -originX, -originY }, moment / 1000 );
            }

            // Things and stains on the floor.
            const int32_t firstArt = place / scale;
            const int32_t lastArt = ( place + count - 1 ) / scale;
            for ( int32_t art = firstArt; art <= lastArt; ++art ) {
                const Color decal = decalRow[art];
                if ( decal == 0 ) {
                    continue;
                }
                const uint32_t rest = 255U - ( decal >> 24U );
                // Fresh blood shines.
                const bool isWet = getRed( decal ) > 30 && getRed( decal ) > getGreen( decal ) * 3 && getRed( decal ) > getBlue( decal ) * 3;
                for ( int32_t i = std::max( art * scale - place, 0 ); i < std::min( ( art + 1 ) * scale - place, count ); ++i ) {
                    Color & color = colors[static_cast<size_t>( i )];
                    uint32_t & shape = shapes[static_cast<size_t>( i )];
                    color = ( ( ( color >> 24U ) * rest / 255U ) << 24U ) | ( ( darken( color, rest + 1 ) + decal ) & 0xFFFFFFU );
                    if ( rest < 40 ) {
                        shape = isWet ? 0xC0808080U : 0x00808080U;
                    }
                    else if ( isWet ) {
                        shape = ( shape & 0xFFFFFFU ) | 0xB0000000U;
                    }
                }
            }

            // The light.
            const float * red = channels[LIGHT_RED].data() + start;
            const float * green = channels[LIGHT_GREEN].data() + start;
            const float * blue = channels[LIGHT_BLUE].data() + start;
            const float * directionX = channels[LIGHT_X].data() + start;
            const float * directionY = channels[LIGHT_Y].data() + start;
            float * resultRed = results[0].data() + start;
            float * resultGreen = results[1].data() + start;
            float * resultBlue = results[2].data() + start;
            const Color * inColors = colors.data();
            const uint32_t * inShapes = shapes.data();
            const float pulse = 0.9F + 0.1F * std::sin( moment * 0.0019F + static_cast<float>( groundY ) * 0.011F / static_cast<float>( scale ) );

            for ( size_t i = 0; i < length; ++i ) {
                const uint32_t color = inColors[i];
                const uint32_t shape = inShapes[i];
                const float normalX = static_cast<float>( static_cast<int32_t>( ( shape >> 8U ) & 255U ) - 128 ) * ( 1 / 127.0F );
                const float normalY = static_cast<float>( static_cast<int32_t>( shape & 255U ) - 128 ) * ( 1 / 127.0F );
                const float gloss = static_cast<float>( static_cast<int32_t>( shape >> 24U ) ) * ( 120.0F / 253.0F );
                const float glow = static_cast<float>( static_cast<int32_t>( color >> 24U ) ) * ( 1 / 255.0F ) * pulse;

                // The surface is bright if it looks to the light.
                const float slope = 1 + ( normalX * directionX[i] + normalY * directionY[i] ) * 0.95F;
                const float power = slope < 0.2F ? 0.2F : slope;
                // The highlight is where the light is reflected directly to the player.
                const float awayX = directionX[i] * 0.5F - normalX;
                const float awayY = directionY[i] * 0.5F - normalY;
                const float close = 1 - ( awayX * awayX + awayY * awayY ) * 5;
                const float mirror = close < 0 ? 0 : close;
                const float highlight = mirror * mirror * mirror * mirror * gloss;

                resultRed[i] = static_cast<float>( static_cast<int32_t>( ( color >> 16U ) & 255U ) ) * ( red[i] * power + glow ) + red[i] * highlight;
                resultGreen[i] = static_cast<float>( static_cast<int32_t>( ( color >> 8U ) & 255U ) ) * ( green[i] * power + glow ) + green[i] * highlight;
                resultBlue[i] = static_cast<float>( static_cast<int32_t>( color & 255U ) ) * ( blue[i] * power + glow ) + blue[i] * highlight;
            }

            // Shadows and glow.
            if ( firstHaze <= lastHaze ) {
                const float step = 1.0F / static_cast<float>( scale );
                const float shift = ( static_cast<float>( place - left * scale ) + 0.5F ) * step - 0.5F;
                const int32_t from = std::max( ( left + firstHaze ) * scale - place, 0 );
                const int32_t to = std::min( ( left + lastHaze ) * scale - place, count );
                for ( int32_t i = from; i < to; ++i ) {
                    const float column = std::max( shift + static_cast<float>( i ) * step, 0.0F );
                    const size_t index = std::min( static_cast<size_t>( column ), static_cast<size_t>( haze.width ) - 2 );
                    const float part = column - static_cast<float>( index );
                    const auto get = [index, part]( const std::vector<float> & values ) { return values[index] + ( values[index + 1] - values[index] ) * part; };
                    const float clear = 1 - get( hazes[0] ) * ( 1 / 255.0F );
                    const size_t pixel = static_cast<size_t>( i );
                    resultRed[pixel] = resultRed[pixel] * clear + get( hazes[1] );
                    resultGreen[pixel] = resultGreen[pixel] * clear + get( hazes[2] );
                    resultBlue[pixel] = resultBlue[pixel] * clear + get( hazes[3] );
                }
            }

            // The fog. A weak noise hides steps between similar dark colors.
            const float * foggyRed = channels[FOG_RED].data() + start;
            const float * foggyGreen = channels[FOG_GREEN].data() + start;
            const float * foggyBlue = channels[FOG_BLUE].data() + start;
            const float * clear = channels[FOG_CLEAR].data() + start;
            const float * noise = roundingNoise.data() + noiseShift + start;
            Color * target = out + start;
            for ( size_t i = 0; i < length; ++i ) {
                const float r = resultRed[i] * clear[i] + foggyRed[i] + noise[i];
                const float g = resultGreen[i] * clear[i] + foggyGreen[i] + noise[i];
                const float b = resultBlue[i] * clear[i] + foggyBlue[i] + noise[i];
                const uint32_t outRed = static_cast<uint32_t>( static_cast<int32_t>( r > 255 ? 255.0F : r ) );
                const uint32_t outGreen = static_cast<uint32_t>( static_cast<int32_t>( g > 255 ? 255.0F : g ) );
                const uint32_t outBlue = static_cast<uint32_t>( static_cast<int32_t>( b > 255 ? 255.0F : b ) );
                target[i] = opaque | ( outRed << 16U ) | ( outGreen << 8U ) | outBlue;
            }
        }

        // The layer with sharp pixels.
        const int32_t sceneY = artY - top;
        if ( sceneY < 0 || sceneY >= scene.height ) {
            return;
        }
        const Color * pixels = scene.getRow( sceneY );
        for ( int32_t column = 0; column < scene.width; ++column ) {
            const Color color = pixels[column];
            if ( color == 0 ) {
                continue;
            }
            const uint32_t rest = 255U - ( color >> 24U );
            const int32_t from = std::max( ( left + column ) * scale - groundX, 0 );
            const int32_t to = std::min( ( left + column + 1 ) * scale - groundX, outputWidth );
            for ( int32_t x = from; x < to; ++x ) {
                out[x] = rest == 0 ? color : opaque | ( ( darken( out[x], rest + 1 ) + color ) & 0xFFFFFFU );
            }
        }
    }

    // ---------------------------------------------------------------- Drawing on the screen

    void View::Data::copyBackground( const int32_t fromX, const int32_t fromY, const int32_t toX, const int32_t toY )
    {
        // The area is in pixels of the floor.
        const int32_t startX = std::max( fromX * scale + originX, 0 );
        const int32_t endX = std::min( toX * scale + originX, outputWidth );
        const int32_t endY = std::min( toY * scale + originY, outputHeight );
        if ( startX >= endX ) {
            return;
        }

        for ( int32_t y = std::max( fromY * scale + originY, 0 ); y < endY; ++y ) {
            const ptrdiff_t start = static_cast<ptrdiff_t>( y ) * outputWidth + startX;
            std::memcpy( output + start, background.data() + start, static_cast<size_t>( endX - startX ) * sizeof( Color ) );
        }
    }

    void View::Data::fillScreen( const int32_t fromX, const int32_t fromY, const int32_t toX, const int32_t toY, const Color color )
    {
        const int32_t startX = std::max( fromX, 0 );
        const int32_t endX = std::min( toX, outputWidth );
        const int32_t endY = std::min( toY, outputHeight );
        for ( int32_t y = std::max( fromY, 0 ); y < endY; ++y ) {
            Color * row = output + static_cast<ptrdiff_t>( y ) * outputWidth;
            for ( int32_t x = startX; x < endX; ++x ) {
                row[x] = color | opaque;
            }
        }
    }

    void View::Data::blendScreen( const int32_t fromX, const int32_t fromY, const int32_t toX, const int32_t toY, const Color color, const uint32_t alpha )
    {
        const int32_t startX = std::max( fromX, 0 );
        const int32_t endX = std::min( toX, outputWidth );
        const int32_t endY = std::min( toY, outputHeight );
        for ( int32_t y = std::max( fromY, 0 ); y < endY; ++y ) {
            Color * row = output + static_cast<ptrdiff_t>( y ) * outputWidth;
            for ( int32_t x = startX; x < endX; ++x ) {
                row[x] = blend( row[x], color, alpha );
            }
        }
    }

    void View::Data::drawBlock( const double x, const double y, const int32_t blockWidth, const int32_t blockHeight, const Color color, const uint32_t alpha )
    {
        const int32_t screenX = toScreenX( x );
        const int32_t screenY = toScreenY( y );
        if ( alpha >= 250 ) {
            fillScreen( screenX, screenY, screenX + blockWidth * scale, screenY + blockHeight * scale, color );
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
            int32_t shiftY{ 0 };
            std::array<uint32_t, 3> light{};
        };

        static std::vector<Column> columns;
        columns.resize( static_cast<size_t>( spriteWidth ) + 2 );

        for ( int32_t i = 0; i < spriteWidth + 2; ++i ) {
            Column & column = columns[static_cast<size_t>( i )];
            column.from = startX + static_cast<int32_t>( std::floor( static_cast<float>( i - 1 ) * stepX + 0.5F ) );
            column.to = startX + static_cast<int32_t>( std::floor( static_cast<float>( i ) * stepX + 0.5F ) );
            column.source = i == 0 || i == spriteWidth + 1 ? -1 : ( style.isFlipped ? spriteWidth - i : i - 1 );
            column.shiftY = -static_cast<int32_t>( std::lround( static_cast<float>( i - 1 - spriteWidth / 2 ) * style.pitch * static_cast<float>( scale ) ) );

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

        const std::array<Color, 256> & colors = getSpriteColors( sprite );
        const uint8_t * image = sprite.image();
        const uint8_t * transform = sprite.singleLayer() ? nullptr : sprite.transform();

        const Body * body = style.body;
        const auto isSolid = [transform, spriteWidth, spriteHeight, body, &style]( const int32_t column, const int32_t row ) {
            return column >= 0 && row >= 0 && row < spriteHeight && ( transform == nullptr || transform[row * spriteWidth + column] == 0 )
                   && ( body == nullptr || !body->isEmpty( column + style.bodyX, row + style.bodyY ) );
        };

        const bool isOutlineSolid = style.outlinePower >= 250;

        for ( int32_t row = -1; row <= std::min( spriteHeight, style.lastRow ); ++row ) {
            const int32_t fromY = startY + static_cast<int32_t>( std::floor( static_cast<float>( row ) * stepY + 0.5F ) );
            const int32_t toY = startY + static_cast<int32_t>( std::floor( static_cast<float>( row + 1 ) * stepY + 0.5F ) );
            if ( fromY >= toY ) {
                continue;
            }
            const int32_t shiftX = static_cast<int32_t>( std::lround( static_cast<float>( style.feetRow - row ) * style.lean * static_cast<float>( scale ) ) );
            const float fog = style.fog * std::clamp( 1 - static_cast<float>( style.feetRow - row ) * style.scaleY * ( 0.5F / fogHeight ), 0.45F, 1.0F );
            const auto cover = [this, fog]( const Color color, const int32_t screenX, const int32_t screenY ) {
                return fog > 0 ? addFog( color, static_cast<float>( screenX - originX ) / static_cast<float>( scale ),
                                         static_cast<float>( screenY - originY ) / static_cast<float>( scale ), fog )
                               : color;
            };

            for ( int32_t i = 0; i < spriteWidth + 2; ++i ) {
                const Column & column = columns[static_cast<size_t>( i )];
                const int32_t blockLeft = column.from + shiftX;
                const int32_t blockRight = column.to + shiftX;
                const int32_t blockTop = fromY + column.shiftY;
                const int32_t blockBottom = toY + column.shiftY;
                if ( blockRight <= 0 || blockLeft >= outputWidth || blockBottom <= 0 || blockTop >= outputHeight ) {
                    continue;
                }

                if ( isSolid( column.source, row ) ) {
                    Color color = colors[image[row * spriteWidth + column.source]];
                    if ( body != nullptr && body->isInside( column.source + style.bodyX, row + style.bodyY ) ) {
                        color = getInsideColor( body->getMatterKind(), column.source + style.bodyX, row + style.bodyY );
                    }
                    if ( style.tintPower > 0 ) {
                        color = blend( color, style.tint, style.tintPower );
                    }

                    const uint32_t r = std::min( ( ( color >> 16U ) & 255U ) * column.light[0] >> 8U, 255U );
                    const uint32_t g = std::min( ( ( color >> 8U ) & 255U ) * column.light[1] >> 8U, 255U );
                    const uint32_t b = std::min( ( color & 255U ) * column.light[2] >> 8U, 255U );
                    color = opaque | ( r << 16U ) | ( g << 8U ) | b;

                    if ( body != nullptr ) {
                        const int32_t bodyX = column.source + style.bodyX;
                        const int32_t bodyY = row + style.bodyY;
                        if ( body->isEdge( bodyX, bodyY ) ) {
                            color = blend( color, getWoundColor( body->getMatterKind() ), 130 );
                        }
                        const uint32_t heat = body->getHeat( bodyX, bodyY );
                        if ( heat > 0 ) {
                            color = blend( color, heat > 150 ? makeColor( 255, 190, 80 ) : makeColor( 220, 50, 16 ), std::min( heat + 40, 256U ) );
                        }
                    }
                    color = cover( color, blockLeft, blockTop );
                    if ( style.flashPower > 0 ) {
                        color = blend( color, style.flash, style.flashPower );
                    }

                    if ( style.alpha >= 250 ) {
                        fillScreen( blockLeft, blockTop, blockRight, blockBottom, color );
                    }
                    else {
                        blendScreen( blockLeft, blockTop, blockRight, blockBottom, color, style.alpha );
                    }
                    continue;
                }

                if ( style.outlinePower > 0
                     && ( isSolid( column.source, row - 1 ) || isSolid( column.source, row + 1 )
                          || ( i > 0 && isSolid( columns[static_cast<size_t>( i - 1 )].source, row ) )
                          || ( i <= spriteWidth && isSolid( columns[static_cast<size_t>( i + 1 )].source, row ) ) ) ) {
                    if ( isOutlineSolid ) {
                        fillScreen( blockLeft, blockTop, blockRight, blockBottom, cover( style.outline, blockLeft, blockTop ) );
                    }
                    else {
                        blendScreen( blockLeft, blockTop, blockRight, blockBottom, cover( style.outline, blockLeft, blockTop ), style.outlinePower );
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

    void View::Data::drawTorchFlame( const float x, const float y, const float flameHeight, const float phase, const float power )
    {
        const int32_t half = static_cast<int32_t>( flameHeight * 0.6F );
        for ( int32_t j = 0; j < static_cast<int32_t>( flameHeight ); ++j ) {
            for ( int32_t i = -half; i <= half; ++i ) {
                const float heat = getTorchHeat( static_cast<float>( i ), static_cast<float>( j ) + 0.5F, flameHeight, static_cast<float>( time ), phase );
                const int32_t sceneX = static_cast<int32_t>( x ) + i - left;
                const int32_t sceneY = static_cast<int32_t>( y ) - 1 - j - top;
                if ( heat > 0.12F && scene.isInside( sceneX, sceneY ) ) {
                    scene.at( sceneX, sceneY ) = darken( 0xFF000000U | getTorchColor( heat ), std::min( static_cast<uint32_t>( power * 256 ), 256U ) );
                }
            }
        }
    }

    void View::Data::drawScreenTorchFlame( const double x, const double y, const float flameHeight, const float phase )
    {
        const int32_t half = static_cast<int32_t>( flameHeight * 0.6F );
        for ( int32_t j = 0; j < static_cast<int32_t>( flameHeight ); ++j ) {
            for ( int32_t i = -half; i <= half; ++i ) {
                const float heat = getTorchHeat( static_cast<float>( i ), static_cast<float>( j ) + 0.5F, flameHeight, static_cast<float>( time ), phase );
                if ( heat > 0.12F ) {
                    drawBlock( x + i, y - 1 - j, 1, 1, 0xFF000000U | getTorchColor( heat ) );
                }
            }
        }
    }

    void View::Data::drawFireOnScreen( const double x, const double y, const float flameHeight, const int32_t seed )
    {
        const float phase = static_cast<float>( seed % 7 );
        drawScreenTorchFlame( x - 10, y - 1, flameHeight * 0.8F, phase );
        drawScreenTorchFlame( x + 9, y, flameHeight, phase + 2.3F );
        drawScreenTorchFlame( x - 1, y + 2, flameHeight * 0.7F, phase + 4.1F );
    }

    void View::Data::drawPuffs()
    {
        for ( const Puff & puff : puffs ) {
            if ( puff.time <= 0 ) {
                continue;
            }

            const std::array<Color, 5> colors = puff.isSmoke ? smokeColors : getExplosionColors( puff.element );
            const float progress = static_cast<float>( puff.time / puff.duration );
            const float radius = puff.radius * ( 0.45F + 0.55F * std::min( progress * 5, 1.0F ) ) * ( 1 - 0.25F * progress );
            const int32_t size = static_cast<int32_t>( std::ceil( radius ) );
            for ( int32_t dy = -size; dy <= size; ++dy ) {
                for ( int32_t dx = -size; dx <= size; ++dx ) {
                    const float noise = getSmoothNoise( static_cast<float>( dx + 64 ) / 4.5F, static_cast<float>( dy + 64 ) / 4.5F, 1024, puff.seed );
                    // The light comes from above: the ball looks like a volume.
                    const float distance = std::hypot( static_cast<float>( dx ), static_cast<float>( dy ) ) / radius + ( noise - 0.5F ) * 0.5F;
                    if ( distance > 1 || noise < ( progress - 0.45F ) * 1.7F ) {
                        continue;
                    }
                    const float cold = progress * 4.4F + distance * 1.9F + static_cast<float>( dy ) / radius * 0.6F - 0.4F + ( noise - 0.5F ) * 1.1F;
                    drawBlock( static_cast<double>( puff.x ) + dx, static_cast<double>( puff.y ) + dy, 1, 1,
                               colors[static_cast<size_t>( std::clamp( static_cast<int32_t>( cold ), 0, 4 ) )] );
                }
            }
        }
    }

    void View::Data::drawSlashes()
    {
        for ( const Slash & slash : slashes ) {
            if ( slash.time < 0 ) {
                continue;
            }

            const double progress = slash.time / slash.duration;
            // The front edge is fast, the tail follows it.
            const double head = 1 - ( 1 - std::min( progress * 2.6, 1.0 ) ) * ( 1 - std::min( progress * 2.6, 1.0 ) );
            const double tail = std::max( progress - 0.18, 0.0 ) / 0.82;
            const uint32_t alpha = static_cast<uint32_t>( std::min( ( 1 - progress ) * 1.7, 1.0 ) * 256 );

            const double fullX = static_cast<double>( slash.toX - slash.fromX );
            const double fullY = static_cast<double>( slash.toY - slash.fromY );
            const double length = std::max( std::hypot( fullX, fullY ), 1.0 );
            const double dx = fullX / length;
            const double dy = fullY / length;
            const double size = static_cast<double>( slash.size );
            const Color core = blend( slash.color, makeColor( 255, 255, 255 ), 200 );

            // A stroke is thick in the middle and has sharp ends. 'getPoint' returns a place for 0 .. 1 and a vector across the stroke.
            const auto drawStroke = [this, &slash, core, alpha, head, tail]( const auto & getPoint, const double strokeLength, const double thickness ) {
                const int32_t steps = std::max( static_cast<int32_t>( strokeLength * 1.3 ), 2 );
                for ( int32_t i = 0; i <= steps; ++i ) {
                    const double part = static_cast<double>( i ) / steps;
                    if ( part > head || part < tail ) {
                        continue;
                    }
                    const double place = ( part - tail ) / std::max( head - tail, 0.01 );
                    // The end which moves is the thickest one.
                    const double half = thickness * std::sin( std::min( place * 0.75 + 0.05, 1.0 ) * pi ) * std::min( place * 2.5, 1.0 );
                    const std::array<double, 4> point = getPoint( part );
                    for ( double side = -half; side <= half; side += 1.0 ) {
                        const bool isCore = std::fabs( side ) < half * 0.5 && place > 0.25;
                        drawBlock( point[0] + point[2] * side, point[1] + point[3] * side, 1, 1, isCore ? core : slash.color, isCore ? alpha : alpha * 3 / 4 );
                    }
                }
            };

            const double startX = static_cast<double>( slash.fromX );
            const double startY = static_cast<double>( slash.fromY );
            const double endX = static_cast<double>( slash.toX );
            const double endY = static_cast<double>( slash.toY );
            const double mirror = slash.isMirrored ? -1 : 1;

            const auto drawStar = [this, core, &slash, progress, alpha]( const double x, const double y, const double radius ) {
                const int32_t rayLength = static_cast<int32_t>( radius * ( 1 - progress * progress ) );
                for ( int32_t i = -rayLength; i <= rayLength; ++i ) {
                    const Color color = std::abs( i ) * 2 < rayLength ? core : slash.color;
                    // Rays are thick in the middle.
                    const int32_t half = std::abs( i ) * 3 < rayLength ? 1 : 0;
                    drawBlock( x + i, y - half, 1, half * 2 + 1, color, alpha );
                    drawBlock( x - half, y + i, half * 2 + 1, 1, color, alpha );
                    if ( std::abs( i ) * 5 < rayLength * 3 ) {
                        drawBlock( x + i, y + i, 1, 1, color, alpha * 3 / 4 );
                        drawBlock( x + i, y - i, 1, 1, color, alpha * 3 / 4 );
                    }
                }
            };

            switch ( slash.kind ) {
            case SlashKind::THRUST:
                for ( int32_t i = -1; i <= 1; ++i ) {
                    // One long line and two short ones around it.
                    const double from = i == 0 ? 0.30 : 0.46;
                    const double to = i == 0 ? 1.0 : 0.80;
                    drawStroke(
                        [=]( const double part ) {
                            const double place = from + ( to - from ) * part;
                            return std::array<double, 4>{ startX + fullX * place - dy * i * 6, startY + fullY * place + dx * i * 6, -dy, dx };
                        },
                        length * ( to - from ), i == 0 ? 2.6 : 1.0 );
                }
                break;
            case SlashKind::SWEEP: {
                const double radius = size * 1.25;
                const double middle = std::atan2( dy, dx );
                const double centerX = startX + dx * 6;
                const double centerY = startY + dy * 6;
                drawStroke(
                    [=]( const double part ) {
                        const double angle = middle + mirror * ( part - 0.5 ) * 2.5;
                        const double rayX = std::cos( angle );
                        const double rayY = std::sin( angle );
                        return std::array<double, 4>{ centerX + rayX * radius, centerY + rayY * radius * 0.86, rayX, rayY };
                    },
                    radius * 2.5, 4.2 );
                break;
            }
            case SlashKind::CLAWS:
                for ( int32_t i = -1; i <= 1; ++i ) {
                    // Cuts go down across the target, the middle one is longer.
                    const double cut = size * ( i == 0 ? 1.25 : 0.95 );
                    const double shift = i * size * 0.30;
                    drawStroke(
                        [=]( const double part ) {
                            const double along = ( part - 0.5 ) * cut;
                            const double bend = std::sin( part * pi ) * 3.5;
                            return std::array<double, 4>{ endX + mirror * ( along * 0.62 + bend ) + shift, endY + along * 0.85 - bend * 0.5, 0.80, -0.60 };
                        },
                        cut, 1.9 );
                }
                break;
            case SlashKind::BITE: {
                // Two jaws: arcs with sharp ends which meet in the middle.
                const double gap = size * 0.55 * ( 1 - std::min( progress / 0.25, 1.0 ) );
                for ( int32_t jaw = -1; jaw <= 1; jaw += 2 ) {
                    drawStroke(
                        [=]( const double part ) {
                            const double angle = pi * ( 0.12 + 0.76 * part );
                            return std::array<double, 4>{ endX - mirror * std::cos( angle ) * size * 0.72,
                                                          endY + jaw * ( gap + size * 0.50 * std::sin( angle ) - size * 0.10 ), mirror * std::cos( angle ) * 0.5,
                                                          jaw * std::sin( angle ) };
                        },
                        size * 2.0, 2.4 );
                    for ( int32_t i = -1; i <= 1 && progress > 0.12; ++i ) {
                        // Traces of the biggest teeth.
                        for ( int32_t row = 0; row < 6; ++row ) {
                            const int32_t toothWidth = row < 3 ? 2 : 1;
                            drawBlock( endX + i * size * 0.34, endY + jaw * ( gap + size * 0.36 - row ), toothWidth, 1, core, alpha );
                        }
                    }
                }
                break;
            }
            case SlashKind::STAB:
                drawStroke( [=]( const double
                                     part ) { return std::array<double, 4>{ startX + fullX * ( 0.35 + part * 0.8 ), startY + fullY * ( 0.35 + part * 0.8 ), -dy, dx }; },
                            length * 0.8, 1.6 );
                drawStar( endX, endY, size * 0.55 );
                break;
            case SlashKind::CRUSH: {
                const double middle = std::atan2( dy, dx );
                drawStroke(
                    [=]( const double part ) {
                        const double angle = middle + mirror * ( part - 0.5 ) * 2.2;
                        return std::array<double, 4>{ startX + std::cos( angle ) * size * 1.3, startY + std::sin( angle ) * size * 1.1, std::cos( angle ),
                                                      std::sin( angle ) };
                    },
                    size * 2.6, 6.0 );
                drawStar( endX, endY, size * 0.9 );
                break;
            }
            default:
                break;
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

    static Color getTraitColor( const Trait trait )
    {
        switch ( trait ) {
        case Trait::EXPLOSIVE:
            return makeColor( 255, 236, 70 );
        case Trait::SPLITTING:
            return makeColor( 180, 255, 50 );
        case Trait::GUARDIAN:
            return makeColor( 70, 150, 255 );
        case Trait::FIERY:
            return makeColor( 255, 130, 20 );
        case Trait::SWIFT:
            return makeColor( 255, 255, 255 );
        case Trait::BLINKING:
            return makeColor( 240, 70, 255 );
        default:
            break;
        }

        return makeColor( 255, 200, 60 );
    }

    bool View::Data::getPose( const Visual & visual, Pose & pose ) const
    {
        const CreatureImages & images = getCreatureImages( visual.actor.monsterId );
        const bool isDead = visual.deathTime >= 0;
        const bool isFrozen = visual.actor.has( Status::FROZEN );

        // One step is one tile while everybody runs. Those who have their own clock are much slower, so they make two steps. Otherwise they would slide.
        const bool isSlow = turnDuration > 0 && visual.actor.id != heroId;
        const float walkedSteps = visual.walked / static_cast<float>( tileSize ) * ( isSlow && getStepDuration( visual ) > 340 ? 2.0F : 1.0F );
        // Which part of the current step is behind.
        const float stepPart = walkedSteps - std::floor( walkedSteps );

        // The number of the frame in the walking animation.
        int32_t moveIndex = -1;
        if ( !isDead && !isFrozen && visual.frames == nullptr && !images.move.empty() ) {
            const bool isMoving
                = ( visual.isStriding && !images.isShapeshifter ) || ( !visual.path.empty() && visual.path.front().kind < ( images.isShapeshifter ? 0 : 2 ) );
            const bool isJumping = !visual.path.empty() && visual.path.front().kind == 1;
            const int32_t count = static_cast<int32_t>( images.move.size() );

            if ( images.isMoveInAir ) {
                // Wings do not depend on the distance. The creature does not land at once, otherwise it would be blinking between two short moves.
                if ( isMoving || isJumping || ( visual.restTime < 380 && !images.isShapeshifter ) ) {
                    moveIndex = static_cast<int32_t>( visual.age / 75 ) % count;
                }
            }
            else if ( isMoving ) {
                // The full cycle takes two steps.
                const size_t leg = static_cast<size_t>( std::floor( walkedSteps ) ) % 2;
                const int32_t from = images.movePoses[leg];
                const int32_t to = images.movePoses[1 - leg];
                const int32_t stride = images.moveStrides[leg];

                // Legs are together on the floor and wide apart in the air. The widest pose is the most expressive one, so it is visible longer if everything is fast.
                const float side = stepPart * 2 - 1;
                const float part = std::pow( std::fabs( side ), isSlow ? 1.0F : 1.5F );
                const int32_t edge = side < 0 ? from : to;
                const int32_t length = side < 0 ? ( stride - edge + count ) % count : ( edge - stride + count ) % count;
                const int32_t shift = static_cast<int32_t>( std::lround( part * static_cast<float>( length ) ) );
                moveIndex = ( side < 0 ? stride - shift + count : stride + shift ) % count;
            }
        }
        const bool isWalking = moveIndex >= 0;

        int32_t frame = images.idle.front();
        if ( isDead ) {
            frame = visual.deathFrame;
        }
        else if ( isFrozen ) {
            frame = images.idle.front();
        }
        else if ( isWalking ) {
            frame = images.move[static_cast<size_t>( moveIndex )];
        }
        else if ( visual.frames != nullptr && !visual.frames->empty() ) {
            frame = ( *visual.frames )[getFrameIndex( visual )];
        }
        else if ( visual.windup > 0 && visual.windupFrames != nullptr ) {
            const size_t index = static_cast<size_t>( std::lround( visual.windup * static_cast<float>( visual.windupFrame ) ) );
            frame = ( *visual.windupFrames )[std::min( index, visual.windupFrames->size() - 1 )];
        }
        else if ( images.idle.size() > 1 ) {
            frame = images.idle[static_cast<size_t>( visual.age / 140 ) % images.idle.size()];
        }

        const fheroes2::Sprite & sprite = getCreatureImage( images.icnId, static_cast<uint32_t>( frame ) );
        if ( sprite.empty() ) {
            return false;
        }

        float x = visual.x;
        float y = visual.y;
        float jump = 0;
        SpriteStyle & style = pose.style;

        const float age = static_cast<float>( visual.age );

        if ( !isDead && !visual.path.empty() ) {
            const Waypoint & point = visual.path.front();
            if ( point.kind != 0 ) {
                const float distance = std::hypot( point.x - visual.x, point.y - visual.y );
                const float progress = 1 - std::min( distance / std::max( point.length, 1.0F ), 1.0F );
                jump += std::sin( progress * static_cast<float>( pi ) ) * ( point.kind == 1 ? 16.0F : 5.0F );
            }
        }
        else if ( !isDead && !isFrozen && !visual.isStriding ) {
            // Breathing.
            const float speed = visual.actor.isAwake || visual.actor.id == heroId ? 0.0058F : 0.0024F;
            // It starts smoothly after every stop.
            const float power = static_cast<float>( std::min( visual.restTime / 500, 1.0 ) );
            style.scaleY = 1.0F + power * 0.022F * std::sin( age * speed );
            style.scaleX = 1.0F - power * 0.010F * std::sin( age * speed );
            // The weight goes from one leg to another.
            if ( !images.isWide ) {
                style.lean += power * 0.014F * std::sin( age * speed * 0.5F + 1.1F );
            }
        }

        if ( !isDead ) {
            // Every step is a short leap. The body is pressed down when it lands and is stretched in the air. It fades out after a stop.
            const float wave = std::cos( stepPart * 2 * static_cast<float>( pi ) );
            // Slow creatures walk and do not leap.
            const float power = visual.motion * ( isSlow ? 0.55F : 1.0F );
            const bool isGliding = images.isShapeshifter || visual.actor.isGhost;
            const float weight = std::clamp( static_cast<float>( images.height ) / 60.0F, 0.6F, 2.0F );

            if ( !visual.actor.isFlying && !isGliding ) {
                jump += 4 * stepPart * ( 1 - stepPart ) * ( images.isWide ? 6.0F : 5.5F / weight ) * power;
                style.scaleY *= 1.0F - 0.055F * wave * power;
                style.scaleX *= 1.0F + 0.035F * wave * power;
            }
            else if ( isGliding ) {
                jump += ( 1 - wave ) * 1.2F * visual.motion;
            }

            style.lean += visual.lean;
            if ( images.isWide ) {
                // The front part of an animal goes up at first and lands at first.
                const float swing = std::sin( stepPart * 2 * static_cast<float>( pi ) ) * 0.075F * power;
                style.pitch = visual.actor.isFlying ? 0.0F : ( visual.isLookingLeft ? -swing : swing );
            }
            else if ( !visual.actor.isFlying && !isGliding ) {
                // Moving up and down is not visible from the side, so the body rolls from one leg to another.
                const float sideways = std::max( 1.0F - std::fabs( visual.lean ) * 16.0F, 0.0F );
                style.lean += std::sin( walkedSteps * static_cast<float>( pi ) ) * 0.075F * sideways * power;
            }

            // Turning around takes a moment.
            style.scaleX *= 0.62F + 0.38F * ( visual.isTurnReady ? std::fabs( visual.turn ) : 1.0F );
        }

        if ( visual.actor.isFlying && !isDead ) {
            jump += 5.0F + 3.0F * std::sin( age * 0.0046F );
        }

        if ( !isDead ) {
            const auto [swing, press] = getSwing( visual );
            const float distance = swing * std::fabs( visual.strikePower );
            x += visual.strikeX * distance + visual.strikeSide * std::max( swing, 0.0F ) + visual.shiftX;
            y += visual.strikeY * distance + visual.shiftY;
            // Animals rise before the blow, others lean back.
            if ( images.isWide ) {
                style.pitch += ( visual.isLookingLeft ? 1.0F : -1.0F ) * swing * 0.10F;
            }
            style.lean += visual.strikeX * swing * ( images.isWide ? 0.05F : 0.17F );

            const float squash = std::clamp( visual.squash + press, -0.30F, 0.30F );
            style.scaleY *= 1.0F - squash;
            style.scaleX *= 1.0F + squash * 0.75F;

            if ( freezeTime > 0 && visual.flashTime > 0 ) {
                // Everything stands still and only the victim trembles.
                x += std::sin( static_cast<float>( time ) * 0.36F ) * 1.6F;
            }
        }
        else {
            x += visual.shiftX;
            y += visual.shiftY;
        }

        if ( visual.dropTime >= 0 ) {
            const float part = static_cast<float>( visual.dropTime / dropDuration );
            jump += 170 * ( 1 - part * part );
            style.scaleY *= 1.10F;
            style.scaleX *= 0.94F;
        }

        // Trembling before an attack.
        if ( !isDead && visual.windup > 0 ) {
            x += std::sin( static_cast<float>( time ) * 0.045F ) * 0.8F * visual.windup;
        }

        style.isFlipped = isDead || !visual.isTurnReady ? visual.isLookingLeft : visual.turn < 0;
        style.minLight = ( visual.actor.id == heroId ? 0.55F : 0.40F ) * getMomentLight( visual.x, visual.y );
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
            style.flashPower = static_cast<uint32_t>( std::min( visual.flashTime / flashDuration * 1.15, 1.0 ) * 230 );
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
            else if ( visual.actor.guard > 0 ) {
                // One blow will be stopped.
                style.outline = blend( makeColor( 70, 140, 255 ), makeColor( 220, 240, 255 ), pulse );
                style.outlinePower = 256;
            }
            else if ( visual.actor.isElite ) {
                style.outline = darken( getTraitColor( visual.actor.trait ), pulse );
                style.outlinePower = 256;
            }
            else if ( visual.actor.id == heroId ) {
                if ( !auras.empty() ) {
                    // The colors of several transformations take turns.
                    style.outline = darken( auras[static_cast<size_t>( time / 1100 ) % auras.size()], pulse );
                    style.outlinePower = 256;
                }
            }
            else {
                // A dark line separates creatures from the background.
                style.outline = makeColor( 8, 4, 8 );
                style.outlinePower = 130;
            }
        }

        const int32_t offset = isWalking ? images.moveOffsets[static_cast<size_t>( moveIndex )] : sprite.x() - images.centerX;
        const float offsetX = static_cast<float>( style.isFlipped ? -offset - sprite.width() : offset );
        const float baseY = y + 15 - jump + ( isSwimming( visual ) ? static_cast<float>( swimDepth ) - 2.0F : 0.0F ) + static_cast<float>( isWalking ? images.airDrop : 0 );

        style.body = visual.body.get();
        style.bodyX = offset;
        style.bodyY = sprite.y();
        style.feetRow = -sprite.y();
        if ( isSwimming( visual ) ) {
            style.lastRow = style.feetRow - swimDepth;
        }
        // It is stronger than on the floor, otherwise it looks like the creature stands in front of the fog.
        style.fog = visual.actor.isFlying ? 1.4F : 1.7F;

        pose.sprite = &sprite;
        pose.x = static_cast<double>( x + offsetX * style.scaleX );
        pose.y = static_cast<double>( baseY + static_cast<float>( sprite.y() ) * style.scaleY );
        return true;
    }

    bool View::Data::isSwimming( const Visual & visual ) const
    {
        const Pos pos{ static_cast<int32_t>( visual.x ) / tileSize, static_cast<int32_t>( visual.y ) / tileSize };
        return !visual.actor.isFlying && !visual.actor.isGhost && visual.dropTime < 0 && isInside( pos ) && getType( pos ) == TileType::WATER;
    }

    // Rings around those who swim.
    void View::Data::drawSwimmer( const Visual & visual )
    {
        if ( visual.deathTime >= 0 || !isSwimming( visual ) ) {
            return;
        }

        const Rgb light = getLight( visual.x, visual.y + 9 );
        const GroundLook & look = getLook();
        const Color color = toColor( { look.water.bright.r * light.r, look.water.bright.g * light.g, look.water.bright.b * light.b } );
        const double halfWidth = std::clamp( static_cast<double>( getCreatureImages( visual.actor.monsterId ).width ) * 0.42, 9.0, 24.0 );
        for ( int32_t ring = 0; ring < 2; ++ring ) {
            const double part = std::fmod( time / 1500 + ring * 0.5, 1.0 );
            const double radius = halfWidth + part * 7;
            const uint32_t alpha = static_cast<uint32_t>( ( 1 - part ) * 150 );
            const int32_t count = static_cast<int32_t>( radius * 5 );
            for ( int32_t i = 0; i < count; ++i ) {
                const double angle = 2 * pi * i / count;
                drawBlock( static_cast<double>( visual.x ) + std::cos( angle ) * radius, static_cast<double>( visual.y ) + 14 + std::sin( angle ) * radius * 0.32, 1, 1, color,
                           alpha );
            }
        }
    }

    void View::Data::drawDrips()
    {
        const GroundLook & look = getLook();
        const float seconds = static_cast<float>( std::fmod( time, 4096000.0 ) ) / 1000;
        for ( int32_t y = std::max( top / tileSize, 0 ); y <= ( top + scene.height ) / tileSize + 1; ++y ) {
            for ( int32_t x = std::max( left / tileSize, 0 ); x <= ( left + scene.width ) / tileSize; ++x ) {
                const Pos pos{ x, y };
                if ( !isInside( pos ) || getType( pos ) != TileType::WATER || !isVisible( pos ) ) {
                    continue;
                }

                const Drip drip = getDrip( pos, seconds );
                if ( !drip.isActive || drip.time > 0.30F ) {
                    continue;
                }

                const double placeX = static_cast<double>( x * tileSize ) + static_cast<double>( drip.x );
                const double placeY = static_cast<double>( y * tileSize ) + static_cast<double>( drip.y );
                const Rgb light = getLight( static_cast<float>( placeX ), static_cast<float>( placeY ) );
                const Color color = toColor( { look.water.bright.r * std::min( light.r + 0.15F, 1.2F ), look.water.bright.g * std::min( light.g + 0.15F, 1.2F ),
                                               look.water.bright.b * std::min( light.b + 0.15F, 1.2F ) } );
                if ( drip.time < 0 ) {
                    // It falls faster and faster and becomes longer.
                    const double part = 1 + static_cast<double>( drip.time / dripFallTime );
                    const double lift = 120 * ( 1 - part * part );
                    drawBlock( placeX - 0.5, placeY - lift - 2 - part * 4, 1, 3 + static_cast<int32_t>( part * 4 ), color, static_cast<uint32_t>( 90 + part * 150 ) );
                    continue;
                }

                // A tiny crown.
                const double part = static_cast<double>( drip.time ) / 0.30;
                const double lift = std::sin( part * pi ) * 6;
                const uint32_t alpha = static_cast<uint32_t>( ( 1 - part * part ) * 230 );
                drawBlock( placeX - 0.5, placeY - lift * 1.4, 1, 2, color, alpha );
                drawBlock( placeX - 1.5 - part * 4, placeY - lift, 1, 1, color, alpha );
                drawBlock( placeX + 0.5 + part * 4, placeY - lift, 1, 1, color, alpha );
            }
        }
    }

    void View::Data::drawCreature( const Visual & visual )
    {
        Pose pose;
        if ( visual.deathTime < visual.deathDuration && getPose( visual, pose ) ) {
            const Pos pos{ static_cast<int32_t>( visual.x ) / tileSize, static_cast<int32_t>( visual.y ) / tileSize };
            if ( visual.actor.id != heroId && isInside( pos ) ) {
                const float sight = std::min( visibility[getIndex( pos )] * 1.2F, 1.0F );
                pose.style.alpha = static_cast<uint32_t>( static_cast<float>( pose.style.alpha ) * sight );
                if ( sight < 1.0F ) {
                    pose.style.outlinePower = static_cast<uint32_t>( static_cast<float>( pose.style.outlinePower ) * sight );
                }
            }
            if ( visual.actor.id == heroId && turnDuration > 0 && world.safeTicks > 0 && visual.deathTime < 0 && std::fmod( time, 130.0 ) < 60 ) {
                // Nobody can hurt him now.
                pose.style.alpha = 105;
            }
            drawSprite( *pose.sprite, pose.x, pose.y, pose.style );
            drawSwimmer( visual );
        }
    }

    void View::Data::drawShadowOfHero()
    {
        const Visual * hero = getVisual( heroId );
        if ( hero == nullptr || hero->deathTime >= 0 ) {
            return;
        }

        Visual shadow = *hero;
        shadow.x = shadowX;
        shadow.y = shadowY;
        shadow.body = nullptr;

        Pose pose;
        if ( !getPose( shadow, pose ) ) {
            return;
        }

        pose.style.body = nullptr;
        pose.style.flash = makeColor( 40, 14, 70 );
        pose.style.flashPower = 225;
        pose.style.alpha = static_cast<uint32_t>( 165 + 30 * std::sin( time * 0.004 ) );
        pose.style.outline = makeColor( 150, 80, 230 );
        pose.style.outlinePower = 170;
        drawSprite( *pose.sprite, pose.x, pose.y, pose.style );
    }

    // Dust, spores and sparks which are always in the air. Every one has its own place on the floor, places are repeated far enough from each other.
    void View::Data::drawMotes()
    {
        const GroundLook & look = getLook();
        const double areaWidth = scene.width + 80;
        const double areaHeight = scene.height + 80;
        const double seconds = time / 1000;
        const Color own = toColor( look.mote );
        // They are smaller than pixels of creatures.
        const int32_t size = std::max( scale * 2 / 3, 1 );

        for ( int32_t i = 0; i < look.moteCount; ++i ) {
            const double phase = static_cast<double>( getNoise( i, 1, 941 ) ) * 6.28;
            const double speed = 0.6 + 0.8 * static_cast<double>( getNoise( i, 2, 941 ) );
            const double x = static_cast<double>( getNoise( i, 3, 941 ) ) * areaWidth + std::sin( seconds * 0.7 * speed + phase ) * 16
                             + static_cast<double>( look.fogSpeedX ) * seconds * 0.5 * speed;
            const double y = static_cast<double>( getNoise( i, 4, 941 ) ) * areaHeight + std::sin( seconds * 0.9 * speed + phase * 2 ) * 7
                             + static_cast<double>( look.moteSpeed ) * seconds * speed;
            const double shiftX = left - 40;
            const double shiftY = top - 40;
            const double artX = shiftX + ( x - shiftX ) - std::floor( ( x - shiftX ) / areaWidth ) * areaWidth;
            const double artY = shiftY + ( y - shiftY ) - std::floor( ( y - shiftY ) / areaHeight ) * areaHeight;

            const Pos pos{ static_cast<int32_t>( std::floor( artX / tileSize ) ), static_cast<int32_t>( std::floor( artY / tileSize ) ) };
            if ( !isInside( pos ) || isWallType( getType( pos ) ) ) {
                continue;
            }
            const float visible = visibility[getIndex( pos )];
            const float blink = 0.55F + 0.45F * static_cast<float>( std::sin( seconds * 1.7 * speed + phase * 3 ) );
            Color color = own;
            float power = visible * blink;
            if ( !look.isMoteGlowing ) {
                const Rgb light = getLight( static_cast<float>( artX ), static_cast<float>( artY ) );
                color = toColor( { look.mote.r * light.r, look.mote.g * light.g, look.mote.b * light.b } );
                power *= 0.75F;
            }
            const uint32_t alpha = static_cast<uint32_t>( power * 230 );
            if ( alpha < 12 ) {
                continue;
            }
            const int32_t screenX = toScreenX( artX );
            const int32_t screenY = toScreenY( artY );
            blendScreen( screenX, screenY, screenX + size, screenY + size, color, alpha );
            if ( look.isMoteGlowing ) {
                blendScreen( screenX - size, screenY, screenX + 2 * size, screenY + size, color, alpha / 4 );
                blendScreen( screenX, screenY - size, screenX + size, screenY + 2 * size, color, alpha / 4 );
            }
        }
    }

    void View::Data::drawGrains()
    {
        for ( const Grain & grain : grains ) {
            if ( !isVisible( { static_cast<int32_t>( grain.x ) / tileSize, static_cast<int32_t>( grain.y ) / tileSize } ) ) {
                continue;
            }

            Color color = grain.color;
            if ( grain.kind == GrainKind::EMBER ) {
                const float heat = grain.life / grain.maxLife;
                color = heat > 0.5F ? blend( makeColor( 255, 130, 24 ), makeColor( 255, 226, 120 ), static_cast<uint32_t>( ( heat - 0.5F ) * 512 ) )
                                    : blend( makeColor( 70, 16, 8 ), makeColor( 255, 130, 24 ), static_cast<uint32_t>( heat * 512 ) );
            }
            else if ( grain.kind == GrainKind::LIGHT ) {
                color = darken( color, static_cast<uint32_t>( std::min( grain.life / grain.maxLife * 1.6F, 1.0F ) * 256 ) );
            }
            else {
                const Rgb light = getLight( grain.x, grain.y );
                const float minimum = 0.42F;
                color = toColor( { static_cast<float>( getRed( color ) ) * std::max( light.r, minimum ),
                                   static_cast<float>( getGreen( color ) ) * std::max( light.g, minimum ),
                                   static_cast<float>( getBlue( color ) ) * std::max( light.b, minimum ) } );
            }
            drawBlock( static_cast<double>( grain.x ), static_cast<double>( grain.y - grain.z ), grain.size, grain.size, color );
        }
    }

    void View::Data::drawChunks()
    {
        for ( const Chunk & chunk : chunks ) {
            if ( !isVisible( { static_cast<int32_t>( chunk.x ) / tileSize, static_cast<int32_t>( chunk.y ) / tileSize } ) ) {
                continue;
            }

            const int32_t radius = chunk.getRadius();
            const double x = static_cast<double>( chunk.x );
            const double y = static_cast<double>( chunk.y );
            const int32_t half = chunk.width / 3 + 1;
            drawBlock( x - half, y, half * 2, 2, makeColor( 8, 5, 6 ), 90 );

            Rgb light = getLight( chunk.x, chunk.y );
            light = { std::max( light.r, 0.42F ), std::max( light.g, 0.42F ), std::max( light.b, 0.42F ) };
            const float cosine = std::cos( chunk.angle );
            const float sine = std::sin( chunk.angle );
            for ( int32_t dy = -radius; dy <= radius; ++dy ) {
                for ( int32_t dx = -radius; dx <= radius; ++dx ) {
                    const Color color = chunk.getPixel( dx, dy, cosine, sine );
                    if ( color != 0 ) {
                        drawBlock( x + dx, y - static_cast<double>( chunk.z ) + dy, 1, 1,
                                   toColor( { static_cast<float>( getRed( color ) ) * light.r, static_cast<float>( getGreen( color ) ) * light.g,
                                              static_cast<float>( getBlue( color ) ) * light.b } ) );
                    }
                }
            }
        }
    }

    void View::Data::drawPickup( const Pickup & pickup )
    {
        const double phase = static_cast<double>( getHash( pickup.pos.x, pickup.pos.y, 6 ) % 628 ) / 100.0;
        const double bob = std::sin( time * 0.0038 + phase ) * 2.6;
        const double x = static_cast<double>( getCenterX( pickup.pos ) );
        const double y = static_cast<double>( getCenterY( pickup.pos ) );

        SpriteStyle style;
        style.lightY = static_cast<float>( y ) + 6;
        style.fog = 1.2F;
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
            if ( pickup.isMelting && world.floor.eventTurns < 30 ) {
                style.alpha = static_cast<uint32_t>( 170 + 80 * std::sin( static_cast<float>( time ) * 0.012F ) );
            }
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
            if ( pickup.value == 2 ) {
                // The curse is visible from afar.
                style.outline = makeColor( 255, 40, 40 );
                style.tint = makeColor( 150, 20, 30 );
                style.tintPower = 70;
                drawCentered( Assets::getImage( ICN::OBJNRSRC, 19 ), 1.2F, 0 );
                style.tintPower = 0;
                style.outline = makeColor( 40, 0, 0 );
                drawCentered( Assets::getImage( ICN::SPELLS, 25 ), 0.7F, 26 + bob );
                break;
            }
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

            style.minLight = 0.95F;
            style.outline = getRarityColor( getItem( pickup.itemId ).rarity );
            drawCentered( getArtifactImage( pickup.itemId ), 1.0F, 12 + bob );
            break;
        }
        default:
            break;
        }
    }

    const fheroes2::Sprite & View::Data::getArtifactImage( const int32_t itemId ) const
    {
        const uint32_t artifact = static_cast<uint32_t>( std::max( getItem( itemId ).artifactId - 1, 0 ) );
        // Pictures from the map have no background. The most powerful artifacts have only pictures with frames.
        const uint32_t mapImage = artifact * 2 + 1;
        const bool isOnMap = artifact > 3 && mapImage < 163 && Assets::getImage( ICN::OBJNARTI, mapImage ).width() > 4;
        return isOnMap ? Assets::getImage( ICN::OBJNARTI, mapImage ) : Assets::getImage( ICN::ARTFX, artifact );
    }

    void View::Data::drawKeg( const Pos & pos, const bool isBurning )
    {
        const double x = static_cast<double>( getCenterX( pos ) );
        const double y = static_cast<double>( getCenterY( pos ) );
        const fheroes2::Sprite & sprite = Assets::getImage( ICN::COBJ0003, 0 );

        SpriteStyle style;
        style.lightY = static_cast<float>( y ) + 6;
        style.fog = 1.2F;
        style.minLight = 0.5F;
        style.outline = makeColor( 10, 6, 8 );
        style.outlinePower = 256;
        if ( isBurning ) {
            // It is going to explode at any moment.
            style.flash = makeColor( 255, 90, 20 );
            style.flashPower = static_cast<uint32_t>( 90 + 80 * std::sin( static_cast<float>( time ) * 0.03F ) );
        }
        drawSprite( sprite, x - sprite.width() / 2, y + 16 - sprite.height(), style );

        // The powder is black and the fuse is always ready.
        drawBlock( x + 2, y + 6 - sprite.height(), 2, 11, makeColor( 220, 200, 160 ) );
        if ( isBurning ) {
            drawFireOnScreen( x + 3, y + 8 - sprite.height(), 16, pos.x );
        }
    }

    void View::Data::drawFixture( const Fixture & fixture )
    {
        const double x = static_cast<double>( getCenterX( fixture.pos ) );
        const double y = static_cast<double>( getCenterY( fixture.pos ) );
        const double bob = std::sin( time * 0.0038 + fixture.pos.x ) * 2.6;

        SpriteStyle style;
        style.lightY = static_cast<float>( y ) + 6;
        style.fog = 1.2F;
        style.minLight = 0.7F;
        style.outline = makeColor( 10, 6, 8 );
        style.outlinePower = 256;

        const auto drawCentered = [this, &style, x, y]( const fheroes2::Sprite & sprite, const float size, const double lift ) {
            style.scaleX = size;
            style.scaleY = size;
            const double realSize = static_cast<double>( size );
            drawSprite( sprite, x - sprite.width() * realSize / 2, y + 16 - sprite.height() * realSize - lift, style );
        };

        // A plate of stone or iron with light upper edge.
        const auto drawPlate = [this, x, y]( const int32_t half, const int32_t from, const int32_t thickness, const Color color ) {
            drawBlock( x - half - 1, y + from - 1, half * 2 + 2, thickness + 2, makeColor( 10, 6, 8 ) );
            drawBlock( x - half, y + from, half * 2, thickness, color );
            drawBlock( x - half, y + from, half * 2, 2, blend( color, makeColor( 255, 250, 230 ), 90 ) );
            drawBlock( x - half, y + from + thickness - 2, half * 2, 2, darken( color, 130 ) );
        };

        const auto drawStanding = [this, &style, x, y]( const int32_t kind, const double lift ) {
            const CreatureImages & images = getCreatureImages( getEnemy( kind ).monsterId );
            const fheroes2::Sprite & sprite = getCreatureImage( images.icnId, static_cast<uint32_t>( images.idle.front() ) );
            style.isFlipped = false;
            drawSprite( sprite, x + sprite.x() - images.centerX, y + 15 - lift + sprite.y(), style );
        };

        switch ( fixture.type ) {
        case FixtureType::IDOL:
            drawPlate( 18, 10, 10, makeColor( 110, 104, 100 ) );
            drawCentered( Assets::getImage( ICN::OBJNMULT, 82 ), 1.6F, 5 );
            break;
        case FixtureType::CAGE: {
            const Color iron = makeColor( 120, 122, 134 );
            // Big prisoners need bigger cages.
            const int32_t cageHeight = std::clamp( getCreatureImages( getEnemy( fixture.value ).monsterId ).height, 58, 92 );
            drawPlate( 21, 13, 6, iron );
            style.minLight = 0.8F;
            drawStanding( fixture.value, 2 );
            for ( int32_t i = 0; i < 6; ++i ) {
                const double barX = x - 21 + i * 8;
                drawBlock( barX - 1, y - cageHeight + 6, 4, cageHeight + 8, makeColor( 8, 6, 10 ), 200 );
                drawBlock( barX, y - cageHeight + 6, 2, cageHeight + 8, i % 2 == 0 ? iron : makeColor( 150, 152, 166 ) );
            }
            drawPlate( 23, -cageHeight, 7, iron );
            // The lock.
            drawBlock( x - 5, y - 14, 11, 10, makeColor( 40, 24, 4 ) );
            drawBlock( x - 4, y - 13, 9, 8, makeColor( 232, 180, 60 ) );
            drawBlock( x - 1, y - 11, 3, 5, makeColor( 40, 24, 4 ) );
            break;
        }
        case FixtureType::STATUE:
            drawPlate( 20, 12, 10, makeColor( 96, 92, 98 ) );
            style.tint = makeColor( 128, 126, 132 );
            style.tintPower = 140;
            // Cold stone, even in the warm light of the torch.
            style.flash = makeColor( 150, 156, 172 );
            style.flashPower = 55;
            style.outline = makeColor( 170, 40, 40 );
            style.minLight = 0.75F;
            drawStanding( fixture.value, 6 );
            break;
        case FixtureType::SCROLL: {
            static const std::array<uint32_t, 3> icons{ 45, 15, 25 };
            drawPlate( 12, 4, 16, makeColor( 116, 74, 40 ) );
            drawPlate( 17, 0, 5, makeColor( 150, 100, 54 ) );
            style.outline = getScrollColor( fixture.value );
            style.minLight = 0.95F;
            drawCentered( Assets::getImage( ICN::OBJNARTI, 53 ), 1.0F, 14 );
            drawCentered( Assets::getImage( ICN::SPELLS, icons[static_cast<size_t>( std::clamp( fixture.value, 0, 2 ) )] ), 0.8F, 36 + bob );
            break;
        }
        case FixtureType::FORGE:
            // A pot with liquid metal.
            for ( int32_t dy = -22; dy <= 15; ++dy ) {
                for ( int32_t dx = -20; dx <= 20; ++dx ) {
                    const int32_t rim = dx * dx + ( dy + 14 ) * ( dy + 14 ) * 6;
                    const int32_t body = dx * dx + ( dy + 2 ) * ( dy + 2 ) * 3 / 2;
                    Color color = 0;
                    if ( rim < 270 ) {
                        const float noise = getSmoothNoise( static_cast<float>( dx + 40 ) / 5, static_cast<float>( dy + 40 + time * 0.012 ) / 3, 512, 5 );
                        color = blend( makeColor( 220, 60, 10 ), makeColor( 255, 240, 130 ), static_cast<uint32_t>( noise * 256 ) );
                    }
                    else if ( rim < 400 ) {
                        color = dy < -14 ? makeColor( 128, 124, 134 ) : makeColor( 82, 78, 88 );
                    }
                    else if ( dy > -14 && body < 400 ) {
                        color = body > 340 ? makeColor( 14, 10, 14 )
                                           : ( dx < -8 ? makeColor( 74, 70, 80 ) : ( dy > 6 ? makeColor( 96, 46, 24 ) : makeColor( 44, 40, 50 ) ) );
                    }
                    else {
                        continue;
                    }
                    drawBlock( x + dx, y + dy, 1, 1, color );
                }
            }
            break;
        case FixtureType::POWDER_KEG:
            drawKeg( fixture.pos, false );
            break;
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
            // Creatures fade away when they leave the light.
            if ( visual.actor.id == heroId || isVisible( pos ) || ( isInside( pos ) && visibility[getIndex( pos )] > 0.05F ) ) {
                order.push_back( &visual );
            }
        }
        std::stable_sort( order.begin(), order.end(), []( const Visual * first, const Visual * second ) { return first->y < second->y; } );

        for ( const Echo & echo : echoes ) {
            SpriteStyle style = echo.pose.style;
            style.alpha = static_cast<uint32_t>( ( 1 - echo.time / echo.duration ) * 140 );
            drawSprite( *echo.pose.sprite, echo.pose.x, echo.pose.y, style );
        }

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

            for ( const Fixture & fixture : fixtures ) {
                if ( fixture.pos.y == y && isVisible( fixture.pos ) ) {
                    drawFixture( fixture );
                }
            }

            for ( const Bomb & bomb : bombs ) {
                if ( bomb.pos.y == y && bomb.isKeg && isVisible( bomb.pos ) ) {
                    drawKeg( bomb.pos, true );
                }
                else if ( bomb.pos.y == y && isVisible( bomb.pos ) ) {
                    // It hops from tile to tile.
                    const double rest = isInside( bomb.from ) ? std::max( 1 - bombTime / 180, 0.0 ) : 0;
                    drawIcon( Icon::BOMB, ( bomb.pos.x + ( bomb.from.x - bomb.pos.x ) * rest ) * tileSize + 17,
                              ( bomb.pos.y + ( bomb.from.y - bomb.pos.y ) * rest ) * tileSize + 20 + std::sin( time * 0.02 ) - 14 * std::sin( rest * pi ), 256 );
                }
            }

            if ( hasShadow && shadowPos.y == y && shadowPos != world.hero.pos && isVisible( shadowPos ) ) {
                drawShadowOfHero();
            }

            const float limit = static_cast<float>( ( y + 1 ) * tileSize );
            while ( next < order.size() && ( order[next]->y < limit || y == lastRow ) ) {
                const Visual & visual = *order[next];
                if ( visual.actor.id == heroId && visual.deathTime < 0 ) {
                    // Every transformation is a circle of sparks which turns around the feet.
                    for ( size_t i = 0; i < auras.size(); ++i ) {
                        const double radius = 24 + 6 * static_cast<double>( i );
                        const double turn = time * ( i % 2 == 0 ? 0.0016 : -0.0016 );
                        for ( int32_t dot = 0; dot < 36; ++dot ) {
                            // Three arcs with gaps, the head of every arc is the brightest.
                            const int32_t place = dot % 12;
                            if ( place > 8 ) {
                                continue;
                            }
                            const double angle = turn + 2 * pi * dot / 36;
                            const bool isHead = place == ( i % 2 == 0 ? 8 : 0 );
                            drawBlock( static_cast<double>( visual.x ) + std::cos( angle ) * radius,
                                       static_cast<double>( visual.y ) + 13 + std::sin( angle ) * radius * 0.45, isHead ? 3 : 2, isHead ? 3 : 2,
                                       isHead ? addLight( auras[i], makeColor( 90, 90, 90 ), 256 ) : auras[i] );
                        }
                    }
                }
                drawCreature( visual );
                ++next;

                // Fire is in front of the creature which stands in it.
                const Pos pos{ static_cast<int32_t>( visual.x ) / tileSize, static_cast<int32_t>( visual.y ) / tileSize };
                if ( isInside( pos ) && cells[getIndex( pos )].fire > 0 ) {
                    drawFireOnScreen( static_cast<double>( getCenterX( pos ) ), static_cast<double>( getCenterY( pos ) ) + 18, 22, pos.x );
                }
                else if ( visual.actor.has( Status::BURNING ) && visual.deathTime < 0 ) {
                    drawFireOnScreen( static_cast<double>( visual.x ), static_cast<double>( visual.y ) + 17, 20, visual.actor.id );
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

    // The torch of the hero flies behind his shoulder.
    void View::Data::drawMagicTorch()
    {
        if ( world.state == RunState::DEAD ) {
            return;
        }

        const float now = static_cast<float>( std::fmod( time, 4096000.0 ) );
        const float part = static_cast<float>( std::clamp( world.torch / static_cast<double>( maxTorch ), 0.0, 1.0 ) );

        TorchPicture torch;
        torch.time = now;
        torch.isBurning = world.torch > 0;
        // The top goes first and the bottom follows it. It also swings a bit on its own.
        torch.lean = 0.16F + std::clamp( flameSpeedX * 1.5F, -0.55F, 0.55F ) + 0.13F * std::sin( now * 0.0021F + 0.7F ) + 0.05F * std::sin( now * 0.0049F );
        torch.x = static_cast<double>( flameX + torch.lean * 8.5F );
        torch.y = static_cast<double>( flameY - flameZ ) - 0.5;
        // The flame stays behind when the torch flies and becomes longer when it falls.
        torch.flameHeight = ( 13 + 10 * part ) * static_cast<float>( 0.4 + 0.6 * flicker ) * std::clamp( 1 + flameSpeedY * 0.8F, 0.8F, 1.25F );
        torch.bend = std::clamp( -flameSpeedX * 2.6F, -0.85F, 0.85F );

        drawTorchPicture( torch, [this]( const double x, const double y, const int32_t width_, const int32_t height_, const uint32_t color, const uint32_t alpha ) {
            drawBlock( x, y, width_, height_, 0xFF000000U | color, alpha );
        } );
    }

    // A golden ring under the creature of the player. Its pointer shows where the creature looks.
    void View::Data::drawHeroRing()
    {
        const Visual * hero = getVisual( heroId );
        if ( hero == nullptr || hero->deathTime >= 0 || world.state == RunState::DEAD ) {
            return;
        }

        const float now = static_cast<float>( std::fmod( time, 4096000.0 ) );
        const float radiusX = std::clamp( static_cast<float>( getCreatureImages( hero->actor.monsterId ).width ) * 0.36F + 7, 19.0F, 42.0F )
                              + 0.8F * std::sin( now * 0.0040F );
        const float radiusY = radiusX * 0.46F;
        const float centerX = hero->x;
        const float centerY = hero->y + 13;

        const Rgb light = getLight( centerX, centerY );
        const float brightness = std::clamp( light.r * 0.4F + light.g * 0.45F + light.b * 0.15F, 0.62F, 1.05F );

        // Which part of the pause between two dashes is over.
        const float dashPart = turnDuration > 0 && world.dashCooldown > 0
                                   ? std::clamp( 1
                                                     - ( static_cast<float>( world.dashCooldown ) - static_cast<float>( clockTime * clockGroupCount / turnDuration ) )
                                                           / static_cast<float>( world.getDashPeriod() ),
                                                 0.0F, 1.0F )
                                   : 2.0F;

        const auto draw = [this, brightness]( const float x, const float y, const Color color, const uint32_t alpha ) {
            // It does not climb walls.
            const Pos pos{ static_cast<int32_t>( std::floor( x / tileSize ) ), static_cast<int32_t>( std::floor( y / tileSize ) ) };
            const Pos lower{ pos.x, static_cast<int32_t>( std::floor( ( y + wallLift ) / tileSize ) ) };
            if ( !isInside( pos ) || !isInside( lower ) || isWallType( getType( pos ) ) || isWallType( getType( lower ) ) ) {
                return;
            }
            drawBlock( static_cast<double>( x ), static_cast<double>( y ), 1, 1, addFog( darken( color, static_cast<uint32_t>( std::min( brightness, 1.0F ) * 256 ) ), x, y, 0.8F ),
                       alpha );
        };

        const int32_t width2 = static_cast<int32_t>( radiusX ) + 3;
        const int32_t height2 = static_cast<int32_t>( radiusY ) + 3;
        for ( int32_t dy = -height2; dy <= height2; ++dy ) {
            for ( int32_t dx = -width2; dx <= width2; ++dx ) {
                const float x = static_cast<float>( dx );
                const float y = static_cast<float>( dy );
                const float distance = std::hypot( x / radiusX, y / radiusY );
                // The distance to the line in pixels.
                const float slope = std::hypot( x / ( radiusX * radiusX ), y / ( radiusY * radiusY ) ) / std::max( distance, 0.01F );
                const float away = ( distance - 1 ) / std::max( slope, 0.001F );
                if ( std::fabs( away ) >= 1.9F ) {
                    continue;
                }
                if ( std::fabs( away ) >= 0.9F ) {
                    draw( centerX + x, centerY + y, makeColor( 26, 12, 10 ), 190 );
                    continue;
                }
                // A shine runs around the metal.
                const float angle = std::atan2( y / radiusY, x / radiusX );
                const float shine = std::pow( 0.5F + 0.5F * std::cos( angle * 2 - now * 0.0030F ), 10.0F );
                Color metal = away < 0 ? makeColor( 244, 190, 70 ) : makeColor( 182, 116, 30 );
                if ( ( angle + static_cast<float>( pi ) / 2 + ( x < 0 && y < 0 ? 2 * static_cast<float>( pi ) : 0.0F ) ) > dashPart * 2 * static_cast<float>( pi ) ) {
                    // The hero cannot dash yet: the ring is cold and fills up like a clock.
                    metal = away < 0 ? makeColor( 96, 88, 100 ) : makeColor( 60, 54, 66 );
                }
                draw( centerX + x, centerY + y, blend( metal, makeColor( 255, 250, 210 ), static_cast<uint32_t>( shine * 230 ) ), 256 );
            }
        }

        // Four violet stones slide along the ring.
        for ( int32_t i = 0; i < 4; ++i ) {
            const float angle = now * 0.0007F + static_cast<float>( i ) * static_cast<float>( pi ) / 2;
            const float x = centerX + std::round( std::cos( angle ) * radiusX );
            const float y = centerY + std::round( std::sin( angle ) * radiusY );
            for ( int32_t dy = -2; dy <= 2; ++dy ) {
                for ( int32_t dx = -2; dx <= 2; ++dx ) {
                    const int32_t far = std::abs( dx ) + std::abs( dy );
                    if ( far <= 2 ) {
                        draw( x + static_cast<float>( dx ), y + static_cast<float>( dy ),
                              far == 2 ? makeColor( 40, 14, 40 ) : ( dx + dy < 0 ? makeColor( 236, 190, 255 ) : makeColor( 160, 80, 236 ) ), 256 );
                    }
                }
            }
        }

        // The pointer.
        const float cosine = std::cos( ringAngle );
        const float sine = std::sin( ringAngle );
        const float push = 3 + 1.2F * std::sin( now * 0.0065F );
        for ( int32_t dy = -height2 - 14; dy <= height2 + 14; ++dy ) {
            for ( int32_t dx = -width2 - 14; dx <= width2 + 14; ++dx ) {
                // The same circle without the perspective.
                const float x = static_cast<float>( dx );
                const float y = static_cast<float>( dy ) / 0.46F;
                const float along = x * cosine + y * sine - radiusX - push;
                const float across = std::fabs( y * cosine - x * sine );
                const float inside = ( 12 - along ) * 0.80F - across;
                if ( along < 0 || inside < 0 ) {
                    continue;
                }
                const bool isEdge = along < 1.3F || inside < 1.9F;
                draw( centerX + static_cast<float>( dx ), centerY + static_cast<float>( dy ),
                      isEdge ? makeColor( 40, 18, 10 ) : ( y * cosine - x * sine < 0 ? makeColor( 255, 230, 120 ) : makeColor( 230, 160, 50 ) ), 256 );
            }
        }
    }

    void View::Data::drawEffects()
    {
        drawMagicTorch();

        drawPuffs();
        drawSlashes();

        for ( const Flight & flight : flights ) {
            if ( flight.time < 0 ) {
                continue;
            }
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
            if ( bolt.time < 0 ) {
                continue;
            }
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

    void View::Data::updateShots( const double deltaTime )
    {
        const float part = turnDuration > 0 ? static_cast<float>( std::min( clockTime * clockGroupCount / turnDuration, 1.0 ) ) : 0.0F;
        constexpr float unit{ static_cast<float>( tileSize ) / static_cast<float>( shotTileSize ) };

        const auto makeFlight = []( const ShotVisual & visual ) {
            Flight flight;
            flight.kind = visual.shot.kind;
            flight.fromX = visual.x - static_cast<float>( visual.shot.speed.x );
            flight.fromY = visual.y - static_cast<float>( visual.shot.speed.y ) - shotHeight;
            flight.toX = visual.x;
            flight.toY = visual.y - shotHeight;
            return flight;
        };

        for ( const Shot & shot : world.shots ) {
            auto iter = std::find_if( shotVisuals.begin(), shotVisuals.end(), [&shot]( const ShotVisual & visual ) { return visual.shot.id == shot.id; } );
            const bool isNew = iter == shotVisuals.end();
            if ( isNew ) {
                shotVisuals.emplace_back();
                iter = shotVisuals.end() - 1;
            }

            iter->shot = shot;
            iter->age += deltaTime;
            // It has already flown a part of the next way. The world will check this way at the next tick, so nobody is hurt before the picture touches him.
            const float x = ( static_cast<float>( shot.place.x ) + static_cast<float>( shot.speed.x ) * part ) * unit;
            const float y = ( static_cast<float>( shot.place.y ) + static_cast<float>( shot.speed.y ) * part ) * unit;
            const Pos tile{ static_cast<int32_t>( x ) / tileSize, static_cast<int32_t>( y ) / tileSize };
            if ( isNew || ( isInside( tile ) && !isWallType( getType( tile ) ) ) ) {
                iter->x = x;
                iter->y = y;
            }

            if ( isNew ) {
                Flight flight = makeFlight( *iter );
                flight.fromX = flight.toX;
                flight.fromY = flight.toY;
                startFlight( flight );
            }
            else if ( effectRandom.get( 0.0F, 1.0F ) < 0.33F && shot.kind != Projectile::ARROW ) {
                const Color color = shot.element == Element::PHYSICAL ? getProjectileColor( shot.kind ) : getElementColor( shot.element );
                addParticles( iter->x, iter->y - shotHeight + 12, 12, 1, 14, color, darken( color, 80 ), 0.28F, ParticleKind::SPARK, 0, 2 );
            }
        }

        shotVisuals.erase( std::remove_if( shotVisuals.begin(), shotVisuals.end(),
                                           [this, &makeFlight]( const ShotVisual & visual ) {
                                               if ( std::any_of( world.shots.begin(), world.shots.end(),
                                                                 [&visual]( const Shot & shot ) { return shot.id == visual.shot.id; } ) ) {
                                                   return false;
                                               }
                                               endFlight( makeFlight( visual ) );
                                               return true;
                                           } ),
                           shotVisuals.end() );
    }

    void View::Data::addShotLights()
    {
        for ( const ShotVisual & visual : shotVisuals ) {
            if ( visual.shot.kind == Projectile::ARROW || visual.shot.kind == Projectile::BONE || visual.shot.kind == Projectile::ROCK ) {
                continue;
            }
            const Color color = getElementColor( visual.shot.element );
            const Rgb light{ static_cast<float>( getRed( color ) ) / 300, static_cast<float>( getGreen( color ) ) / 300, static_cast<float>( getBlue( color ) ) / 300 };
            lights.push_back( { visual.x, visual.y, 95, light, nullptr } );
        }
    }

    // The shadow shows the real place of the shot.
    void View::Data::drawShotShadows()
    {
        for ( const ShotVisual & visual : shotVisuals ) {
            const int32_t radius = visual.shot.radius / 10 + 2;
            for ( int32_t dy = -radius / 2; dy <= radius / 2; ++dy ) {
                for ( int32_t dx = -radius; dx <= radius; ++dx ) {
                    if ( dx * dx + dy * dy * 4 <= radius * radius ) {
                        drawBlock( static_cast<double>( visual.x ) + dx, static_cast<double>( visual.y ) + 6 + dy, 1, 1, makeColor( 0, 0, 0 ), 130 );
                    }
                }
            }
        }
    }

    void View::Data::drawShots()
    {
        const Color danger = makeColor( 235, 36, 20 );

        // Somebody is going to shoot: the charge is growing in front of him.
        for ( const Visual & visual : visuals ) {
            const Intent & intent = visual.actor.intent;
            if ( visual.deathTime >= 0 || turnDuration <= 0 || intent.type != IntentType::AIM || intent.tiles.empty() || visual.actor.has( Status::STUN )
                 || visual.actor.has( Status::FROZEN ) || !isInside( visual.actor.pos ) || visibility[getIndex( visual.actor.pos )] < 0.4F ) {
                continue;
            }

            const double windupTime = turnDuration * std::max( visual.actor.delayLength, 1 ) / clockGroupCount;
            const double progress = std::clamp( ( time - visual.intentTime ) / windupTime, 0.0, 1.0 );
            const float dx = getCenterX( intent.tiles.front() ) - visual.x;
            const float dy = getCenterY( intent.tiles.front() ) - visual.y;
            const float length = std::max( std::hypot( dx, dy ), 1.0F );
            const double x = static_cast<double>( visual.x + dx / length * 19 );
            const double y = static_cast<double>( visual.y + dy / length * 12 - shotHeight );
            const int32_t radius = static_cast<int32_t>( std::lround( 2 + progress * 5 + std::sin( time * 0.03 ) * progress ) );
            drawBall( x, y, radius, danger, makeColor( 255, 190, 120 ) );
        }

        for ( const ShotVisual & visual : shotVisuals ) {
            const Shot & shot = visual.shot;
            const double x = static_cast<double>( visual.x );
            const double y = static_cast<double>( visual.y - shotHeight );
            const Color rim = shot.isFriendly ? makeColor( 90, 220, 120 ) : danger;
            const Color color = shot.element == Element::PHYSICAL ? getProjectileColor( shot.kind ) : getElementColor( shot.element );
            const int32_t radius = std::max( shot.radius / 10, 3 );

            switch ( shot.kind ) {
            case Projectile::ARROW: {
                const double length = std::max( std::hypot( static_cast<double>( shot.speed.x ), static_cast<double>( shot.speed.y ) ), 1.0 );
                const double dx = shot.speed.x / length;
                const double dy = shot.speed.y / length;
                const auto drawPart = [this, x, y, dx, dy]( const double from, const double to, const double side, const Color partColor, const uint32_t alpha ) {
                    drawScreenLine( x - dx * from - dy * side, y - dy * from + dx * side, x - dx * to - dy * side, y - dy * to + dx * side, partColor, alpha );
                };
                for ( const double side : { -2.0, -1.0, 0.0, 1.0, 2.0 } ) {
                    drawPart( 12, 46 - std::fabs( side ) * 8, side, rim, 150 );
                }
                drawPart( -14, 14, 1, makeColor( 30, 16, 8 ), 256 );
                drawPart( -14, 14, -1, makeColor( 30, 16, 8 ), 256 );
                drawPart( -14, 14, 0, makeColor( 255, 220, 160 ), 256 );
                for ( const double side : { -3.0, -2.0, 2.0, 3.0 } ) {
                    drawPart( 8 + std::fabs( side ), 13 + std::fabs( side ), side, makeColor( 245, 245, 250 ), 256 );
                }
                drawBall( x + dx * 13, y + dy * 13, 4, rim, makeColor( 255, 240, 220 ) );
                break;
            }
            case Projectile::BONE:
            case Projectile::ROCK: {
                const int32_t pulse = static_cast<int32_t>( std::lround( std::sin( visual.age * 0.02 ) ) );
                drawBall( x, y, radius + 3 + pulse, darken( rim, 170 ), rim );
                const int32_t icnId = shot.kind == Projectile::ROCK ? ICN::BOULDER : ICN::HALFLMSL;
                const uint32_t count = std::max( Assets::getImageCount( icnId ), 1U );
                const fheroes2::Sprite & sprite = Assets::getImage( icnId, static_cast<uint32_t>( visual.age / 40 ) % count );
                drawSprite( sprite, x - sprite.width() / 2, y - sprite.height() / 2, {} );
                break;
            }
            default: {
                const int32_t pulse = static_cast<int32_t>( std::lround( std::sin( visual.age * 0.02 ) ) );
                drawBall( x, y, radius + 3, darken( rim, 200 ), rim );
                drawBall( x, y, radius + pulse, color, makeColor( 255, 250, 225 ) );
                break;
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

                    fillScreen( startX + x * scale, startY + y * scale, startX + ( x + 1 ) * scale, startY + ( y + 1 ) * scale, color );
                }
            }
        }
    }

    void View::Data::drawPrices()
    {
        std::vector<Pickup> goods = pickups;
        for ( const Fixture & fixture : fixtures ) {
            goods.push_back( { PickupType::GOLD, fixture.pos, 0, 0, getFixtureInfo( world, fixture ).goldPrice, 0, 0 } );
        }

        for ( const Pickup & pickup : goods ) {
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

    uint8_t getNearestColorId( const uint32_t color, const int32_t x, const int32_t y )
    {
        const uint32_t value = ditherPattern[static_cast<size_t>( y & 3 )][static_cast<size_t>( x & 3 )];
        const uint32_t r = std::clamp( ( ( color >> 16U ) & 255U ) + value, 4U, 259U ) - 4U;
        const uint32_t g = std::clamp( ( ( color >> 8U ) & 255U ) + value, 4U, 259U ) - 4U;
        const uint32_t b = std::clamp( ( color & 255U ) + value, 4U, 259U ) - 4U;
        return getPalette().nearest[( ( r >> 2U ) << 12U ) | ( ( g >> 2U ) << 6U ) | ( b >> 2U )];
    }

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

        // Steps of the hero happen all the time in the real time. They must not interrupt everything else that is being shown.
        if ( data.turnDuration > 0 && data.isHeroFree && !data.isSynchronized
             && std::all_of( events.begin(), events.end(), []( const Event & event ) { return event.type == EventType::MOVE && event.value == 0; } ) ) {
            // It is the same for enemies: the clock ticks much faster than any blow is shown.
            for ( const Event & event : events ) {
                data.playEvent( event );
            }
            return;
        }

        if ( events.empty() ) {
            // The clock ticks all the time. If something is still being shown then the picture will be compared with the world after it.
            if ( data.isSynchronized ) {
                data.synchronize();
            }
            return;
        }

        data.freezeTime = 0;
        // The player is not going to wait.
        data.deathMoment.isSlow = data.deathMoment.isHero;

        // Nothing can be lost. The world has already changed, so it is too early to compare it with the picture: those who died in this turn must fall apart first.
        data.isSynchronized = true;
        data.playEverything();

        data.queue = events;
        data.queuePosition = 0;
        data.isAbilityShown = false;
        data.isSynchronized = false;

        // Long chains of events are played faster: the whole turn should not take more than 1/5 of a second.
        double duration = 0;
        int32_t previousStep = -1;
        for ( const Event & event : events ) {
            double eventTime = 0;
            switch ( event.type ) {
            case EventType::ATTACK:
                eventTime = strikeDuration + 25;
                break;
            case EventType::PROJECTILE:
                eventTime = getRange( event.from, event.to ) > 1 ? 100 : 60;
                break;
            case EventType::EXPLOSION:
            case EventType::LIGHTNING:
                eventTime = 60;
                break;
            case EventType::MOVE:
                eventTime = event.value == 1 ? getDashDuration( event ) - strikeDuration : 30;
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

    void View::setTurnDuration( const double duration )
    {
        _data->turnDuration = duration;
    }

    void View::setClockTime( const double time )
    {
        _data->clockTime = std::max( time, 0.0 );
    }

    bool View::isBusy() const
    {
        return !_data->isSynchronized;
    }

    void View::skip()
    {
        // The player never waits for the picture.
        _data->freezeTime = 0;
        _data->playEverything();
    }

    void View::setHeroMotion( const float x, const float y, const float speedX, const float speedY )
    {
        Visual * hero = _data->getVisual( heroId );
        if ( hero == nullptr ) {
            return;
        }

        if ( !_data->isHeroFree ) {
            _data->isHeroFree = true;
            hero->isStriding = false;
            hero->path.clear();
            hero->speed = 0;
        }
        hero->x = x;
        hero->y = y;
        hero->toX = x;
        hero->toY = y;
        _data->heroSpeedX = speedX;
        _data->heroSpeedY = speedY;
    }

    void View::stopHeroMotion()
    {
        _data->stopHeroMotion();
    }

    bool View::isHeroMoving() const
    {
        const Data & data = *_data;
        const Visual * hero = data.getVisual( heroId );
        if ( hero != nullptr && !hero->path.empty() ) {
            // The player does not have to wait for the last part of a usual step.
            const Pos & tile = data.world.hero.pos;
            constexpr float half{ static_cast<float>( tileSize ) / 2 + 2 };
            const bool isInside = std::fabs( hero->x - Data::getCenterX( tile ) ) <= half && std::fabs( hero->y - Data::getCenterY( tile ) ) <= half;
            if ( !isInside || hero->path.size() > 1 || hero->path.front().kind != 0 ) {
                return true;
            }
        }

        const auto isMove
            = [&data]( const Event & event ) { return event.type == EventType::MOVE && event.actorId == heroId && ( event.value != 0 || !data.isHeroFree ); };
        return std::any_of( data.queue.begin() + static_cast<ptrdiff_t>( std::min( data.queuePosition, data.queue.size() ) ), data.queue.end(), isMove )
               || std::any_of( data.delayedEvents.begin(), data.delayedEvents.end(), isMove );
    }

    fheroes2::PointBase2D<float> View::getHeroPlace() const
    {
        const Visual * hero = _data->getVisual( heroId );
        if ( hero == nullptr ) {
            return { Data::getCenterX( _data->world.hero.pos ), Data::getCenterY( _data->world.hero.pos ) };
        }
        return { hero->x, hero->y };
    }

    void View::strike( const Pos & direction, const bool isHarmless )
    {
        Data & data = *_data;
        Visual * hero = data.getVisual( heroId );
        if ( hero == nullptr || hero->deathTime >= 0 ) {
            return;
        }

        const World & world = data.world;

        Event swing;
        swing.type = EventType::ATTACK;
        swing.actorId = heroId;
        swing.from = world.hero.pos;
        swing.to = swing.from + direction;
        swing.element = world.attackElement;
        swing.flag = world.stats.shootingRange > 1;
        data.timeScale = 1;
        data.startStrike( *hero, swing );
        playEventSound( swing, world );

        if ( world.stats.shootingRange <= 0 ) {
            data.blowDirection = direction;
            data.blowDelay = isHarmless ? -1 : hero->strikeImpact;
            return;
        }

        HeroShots::Shot shot;
        shot.element = world.attackElement;
        shot.isArrow = world.heroType != HeroType::MAGE;
        shot.isHarmless = isHarmless;
        shot.direction = direction;
        // Only the movement aside changes the way of the shot.
        constexpr float driftPart{ 0.22F };
        shot.driftX = direction.x == 0 ? data.heroSpeedX * driftPart : 0.0F;
        shot.driftY = direction.y == 0 ? data.heroSpeedY * driftPart : 0.0F;
        shot.range = static_cast<float>( world.stats.shootingRange * tileSize );
        shot.delay = hero->strikeImpact;
        data.heroShots.add( shot );

        Event event;
        event.type = EventType::PROJECTILE;
        event.actorId = heroId;
        event.from = world.hero.pos;
        event.to = world.hero.pos + direction;
        event.value = static_cast<int32_t>( shot.isArrow ? Projectile::ARROW : Projectile::MAGIC );
        playEventSound( event, world );
    }

    std::vector<ShotHit> View::takeStrikes()
    {
        std::vector<ShotHit> hits = _data->heroShots.takeHits();
        hits.insert( hits.end(), _data->blowHits.begin(), _data->blowHits.end() );
        _data->blowHits.clear();
        return hits;
    }

    class View::Data::ScreenPainter final : public EffectPainter
    {
    public:
        explicit ScreenPainter( Data & data )
            : _data( data )
        {
            // Do nothing.
        }

        void drawBlock( const double x, const double y, const int32_t blockWidth, const int32_t blockHeight, const uint32_t rgb, const uint32_t alpha ) override
        {
            _data.drawBlock( x, y, blockWidth, blockHeight, opaque | rgb, alpha );
        }

        void drawItem( const int32_t itemId, const double x, const double y, const float size, const uint32_t alpha, const uint32_t flash ) override
        {
            const fheroes2::Sprite & image = _data.getArtifactImage( itemId );
            SpriteStyle style;
            style.scaleX = size;
            style.scaleY = size;
            style.alpha = alpha;
            style.outline = getRarityColor( getItem( itemId ).rarity );
            style.outlinePower = alpha;
            style.flash = makeColor( 255, 255, 255 );
            style.flashPower = flash;
            _data.drawSprite( image, x - static_cast<double>( image.width() ) * static_cast<double>( size ) / 2,
                              y - static_cast<double>( image.height() ) * static_cast<double>( size ) / 2, style );
        }

    private:
        Data & _data;
    };

    void View::draw( Frame & frame, const int32_t scale, const double deltaTime )
    {
        Data & data = *_data;

        if ( data.width != data.world.floor.width || data.height != data.world.floor.height || data.cells.size() != data.world.floor.cells.size() ) {
            data.reset();
        }

        assert( frame.pixels.size() == static_cast<size_t>( frame.width ) * static_cast<size_t>( frame.height ) );
        data.output = frame.pixels.data();
        data.outputWidth = frame.width;
        data.outputHeight = frame.height;
        data.scale = std::max( scale, 1 );

        const int32_t sceneWidth = data.outputWidth / data.scale + 2;
        const int32_t sceneHeight = data.outputHeight / data.scale + 2;
        if ( data.scene.width != sceneWidth || data.scene.height != sceneHeight ) {
            data.scene.resize( sceneWidth, sceneHeight );
            data.haze.resize( sceneWidth, sceneHeight );
        }

        // The most important deaths are shown slowly.
        double time = std::max( deltaTime, 0.0 );
        data.updateMoment( time );
        time *= data.getMomentSpeed();

        data.time += time;

        const double fullTime = time;
        if ( data.freezeTime > 0 ) {
            // The rest of the frame is not lost, otherwise the length of the pause would depend on the frame rate.
            const double frozen = std::min( data.freezeTime, time );
            data.freezeTime -= frozen;
            time -= frozen;
            for ( Visual & visual : data.visuals ) {
                visual.flashTime = std::max( visual.flashTime - frozen * 0.5, 0.0 );
            }
        }

        data.updateQueue( time );
        data.updateVisuals( time );
        data.updateEffects( time );
        data.updateShots( time );
        data.updateCamera( fullTime );

        // The background: everything that belongs to the floor.
        data.prepareTiles();
        data.collectLights();
        data.updateLight();
        data.applyMomentLight();
        data.updateFog( time );
        data.drawTiles();
        data.drawShadows();
        data.drawMarks();
        data.drawFloorObjects();
        data.drawGlowingEffects();
        data.drawBackground();
        Data::ScreenPainter painter( data );
        data.powerEffects.drawGround( painter );
        data.drawShotShadows();
        data.drawHeroRing();

        // Everything that moves.
        data.drawObjects();
        data.drawGrains();
        data.drawChunks();
        data.drawEffects();
        data.heroShots.draw( painter );
        data.drawDrips();
        data.drawShots();
        data.drawMotes();
        data.powerEffects.drawAir( painter );
        data.drawSigns();
        data.drawTrophy();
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
