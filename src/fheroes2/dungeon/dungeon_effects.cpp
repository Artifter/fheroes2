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

#include "dungeon_effects.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "artifact.h"
#include "dungeon_items.h"
#include "dungeon_world.h"

namespace Dungeon
{
    enum class PowerLook : uint8_t
    {
        SPARKLE,
        BITE,
        IMPACT,
        GEMS,
        CROSSHAIR,
        BACKSTAB,
        RAGE,
        WIND,
        COINS,
        COIN_FLIP,
        COMPASS,
        SHOCKWAVE,
        THORNS,
        RUNES,
        MAGIC_CIRCLE,
        PLAGUE,
        MASK,
        FLAMES,
        CLOVER,
        HEARTS,
        FROST_NOVA,
        ICE,
        SPEED,
        THUNDER,
        BOW,
        WHIRL,
        BREATH,
        CHAIN,
        EYE,
        STAR,
        RISE,
        BONES,
        CURSE,
        PEARL,
        MONEY,
        MONEY_SHIELD,
        BLAST,
        CLOCK,
        HOLY,
        FIRE_RING,
        BLADE,
        BUBBLE,
        STAFF,
        CROWN,
        EGG,
        DOUBLE_SLASH,
        ELEMENTS,
        ANKH,
        SCROLL,
        RAY,
        TORNADO
    };

    namespace
    {
        constexpr float pi{ 3.14159265F };

        constexpr uint32_t white{ 0xFFFFFF };
        constexpr uint32_t gold{ 0xFFD23C };
        constexpr uint32_t darkGold{ 0xC07818 };
        constexpr uint32_t red{ 0xF03020 };
        constexpr uint32_t darkRed{ 0x8C1010 };
        constexpr uint32_t orange{ 0xFF8C20 };
        constexpr uint32_t yellow{ 0xFFF080 };
        constexpr uint32_t green{ 0x60E040 };
        constexpr uint32_t darkGreen{ 0x1E7820 };
        constexpr uint32_t iceBlue{ 0xA0F0FF };
        constexpr uint32_t blue{ 0x4C8CFF };
        constexpr uint32_t violet{ 0xB060FF };
        constexpr uint32_t bone{ 0xF0E8D0 };
        constexpr uint32_t steel{ 0xC8D0DC };
        constexpr uint32_t dark{ 0x140A14 };

        // The place of feet and of the middle of the body relative to the center of the tile.
        constexpr float feet{ 13 };
        constexpr float body{ -20 };

        struct Appearance
        {
            int32_t artifactId;
            PowerLook look;
            double duration;
        };

        constexpr std::array<Appearance, 80> appearances{ {
            { Artifact::SNAKE_RING, PowerLook::BITE, 420 },
            { Artifact::GIANT_FLAIL, PowerLook::IMPACT, 360 },
            { Artifact::ENDLESS_POUCH_GEMS, PowerLook::GEMS, 420 },
            { Artifact::TELESCOPE, PowerLook::RAY, 420 },
            { Artifact::MEDAL_COURAGE, PowerLook::RAGE, 520 },
            { Artifact::GOLDEN_HORSESHOE, PowerLook::COINS, 620 },
            { Artifact::GAMBLER_LUCKY_COIN, PowerLook::COIN_FLIP, 640 },
            { Artifact::TRUE_COMPASS_MOBILITY, PowerLook::COMPASS, 1100 },
            { Artifact::KINETIC_PENDANT, PowerLook::SHOCKWAVE, 480 },
            { Artifact::SPIKED_SHIELD, PowerLook::THORNS, 460 },
            { Artifact::MAGE_RING, PowerLook::RUNES, 620 },
            { Artifact::WIZARD_HAT, PowerLook::MAGIC_CIRCLE, 640 },
            { Artifact::ENDLESS_CORD_WOOD, PowerLook::FLAMES, 520 },
            { Artifact::FOUR_LEAF_CLOVER, PowerLook::CLOVER, 700 },
            { Artifact::PENDANT_LIFE, PowerLook::HEARTS, 900 },
            { Artifact::ENDLESS_POUCH_CRYSTAL, PowerLook::FROST_NOVA, 620 },
            { Artifact::EVERHOT_LAVA_ROCK, PowerLook::FLAMES, 420 },
            { Artifact::TRAVELER_BOOTS_MOBILITY, PowerLook::SPEED, 300 },
            { Artifact::THUNDER_MACE, PowerLook::THUNDER, 420 },
            { Artifact::GOLDEN_BOW, PowerLook::BOW, 300 },
            { Artifact::POWER_AXE, PowerLook::WHIRL, 300 },
            { Artifact::DRAGON_SWORD, PowerLook::BREATH, 620 },
            { Artifact::CASTER_BRACELET, PowerLook::CHAIN, 340 },
            { Artifact::LIGHTNING_ROD, PowerLook::THUNDER, 420 },
            { Artifact::EVERCOLD_ICICLE, PowerLook::ICE, 620 },
            { Artifact::SEEING_EYE_PENDANT, PowerLook::EYE, 360 },
            { Artifact::SAILORS_ASTROLABE_MOBILITY, PowerLook::STAR, 380 },
            { Artifact::PENDANT_DEATH, PowerLook::RISE, 900 },
            { Artifact::SKULLCAP, PowerLook::BONES, 560 },
            { Artifact::FIZBIN_MISFORTUNE, PowerLook::CURSE, 520 },
            { Artifact::WHITE_PEARL, PowerLook::FROST_NOVA, 620 },
            { Artifact::ENDLESS_SACK_GOLD, PowerLook::MONEY, 520 },
            { Artifact::TAX_LIEN, PowerLook::MONEY_SHIELD, 620 },
            { Artifact::ENDLESS_POUCH_SULFUR, PowerLook::BLAST, 420 },
            { Artifact::GOLD_WATCH, PowerLook::CLOCK, 780 },
            { Artifact::HOLY_PENDANT, PowerLook::HOLY, 700 },
            { Artifact::FIRE_CLOAK, PowerLook::FIRE_RING, 620 },
            { Artifact::ULTIMATE_SWORD, PowerLook::BLADE, 320 },
            { Artifact::ULTIMATE_CLOAK, PowerLook::BUBBLE, 560 },
            { Artifact::ULTIMATE_WAND, PowerLook::BUBBLE, 560 },
            { Artifact::ULTIMATE_SHIELD, PowerLook::BUBBLE, 560 },
            { Artifact::ULTIMATE_STAFF, PowerLook::STAFF, 460 },
            { Artifact::ULTIMATE_CROWN, PowerLook::CROWN, 900 },
            { Artifact::GOLDEN_GOOSE, PowerLook::EGG, 1100 },
            { Artifact::BALLISTA, PowerLook::DOUBLE_SLASH, 380 },
            { Artifact::BOOK_ELEMENTS, PowerLook::ELEMENTS, 440 },
            { Artifact::ANKH, PowerLook::ANKH, 1600 },
            { Artifact::ENCHANTED_HOURGLASS, PowerLook::CLOCK, 780 },
            { Artifact::FOREMOST_SCROLL, PowerLook::SCROLL, 440 },
            { Artifact::POWER_RING, PowerLook::IMPACT, 300 },
            { Artifact::RABBIT_FOOT, PowerLook::STAR, 620 },
            { Artifact::ARMORED_GAUNTLETS, PowerLook::CHAIN, 420 },
            { Artifact::DEFENDER_HELM, PowerLook::BUBBLE, 560 },
            { Artifact::SERENITY_PENDANT, PowerLook::PEARL, 620 },
            { Artifact::ARCANE_NECKLACE, PowerLook::CURSE, 420 },
            { Artifact::EVIL_EYE, PowerLook::EYE, 420 },
            { Artifact::WAND_NEGATION, PowerLook::ELEMENTS, 520 },
            { Artifact::ULTIMATE_BOOK, PowerLook::HOLY, 620 },
            { Artifact::BLACK_PEARL, PowerLook::HEARTS, 620 },
            // Transformations.
            { Artifact::ELEMENTAL_RING, PowerLook::FIRE_RING, 1100 },
            { Artifact::LIGHTNING_HELM, PowerLook::THUNDER, 420 },
            { Artifact::ICE_CLOAK, PowerLook::FROST_NOVA, 760 },
            { Artifact::SPIKED_HELM, PowerLook::RISE, 620 },
            { Artifact::ENDLESS_BAG_GOLD, PowerLook::MONEY, 620 },
            { Artifact::DIVINE_BREASTPLATE, PowerLook::BREATH, 620 },
            // Combinations.
            { Artifact::WITCHES_BROACH, PowerLook::PLAGUE, 760 },
            { Artifact::MEDAL_VALOR, PowerLook::ICE, 620 },
            { Artifact::MAJOR_SCROLL, PowerLook::SCROLL, 440 },
            { Artifact::NOMAD_BOOTS_MOBILITY, PowerLook::WIND, 420 },
            { Artifact::MINOR_SCROLL, PowerLook::STAR, 380 },
            { Artifact::HIDEOUS_MASK, PowerLook::BONES, 560 },
            { Artifact::MEDAL_HONOR, PowerLook::COINS, 620 },
            { Artifact::STATESMAN_QUILL, PowerLook::CLOCK, 780 },
            { Artifact::STEALTH_SHIELD, PowerLook::TORNADO, 520 },
            { Artifact::SUPERIOR_SCROLL, PowerLook::RAY, 460 },
            { Artifact::ENDLESS_VIAL_MERCURY, PowerLook::MAGIC_CIRCLE, 640 },
            { Artifact::MEDAL_DISTINCTION, PowerLook::PEARL, 900 },
            { Artifact::ENDLESS_PURSE_GOLD, PowerLook::MONEY, 620 },
            { Artifact::PENDANT_FREE_WILL, PowerLook::THUNDER, 420 },
            { Artifact::MAGIC_BOOK, PowerLook::ICE, 620 },
        } };

        int32_t getArtifactId( const int32_t itemId )
        {
            return itemId > 0 ? getItem( itemId ).artifactId : 0;
        }

        // ------------------------------------------------------------ Mathematics

        float getHash( const uint32_t seed, const int32_t index )
        {
            uint32_t value = seed * 2654435761U + static_cast<uint32_t>( index ) * 40503U + 12345U;
            value ^= value >> 15U;
            value *= 2246822519U;
            value ^= value >> 13U;
            value *= 3266489917U;
            value ^= value >> 16U;
            return static_cast<float>( value & 0xFFFFU ) / 65535.0F;
        }

        // Fast at the beginning, slow at the end.
        float easeOut( const float value )
        {
            const float rest = 1 - std::clamp( value, 0.0F, 1.0F );
            return 1 - rest * rest * rest;
        }

        // Grows a bit too much and returns.
        float popOut( const float value )
        {
            const float part = std::clamp( value, 0.0F, 1.0F ) - 1;
            return 1 + 2.7F * part * part * part + 1.7F * part * part;
        }

        uint32_t getAlpha( const float value )
        {
            return static_cast<uint32_t>( std::clamp( value, 0.0F, 1.0F ) * 256 );
        }

        // 1 until 'start' and then goes down to 0.
        float getFade( const float progress, const float start )
        {
            return progress < start ? 1.0F : std::clamp( ( 1 - progress ) / ( 1 - start ), 0.0F, 1.0F );
        }

        // 0 before 'from', 1 after 'to'.
        float getPart( const float progress, const float from, const float to )
        {
            return std::clamp( ( progress - from ) / ( to - from ), 0.0F, 1.0F );
        }

        uint32_t mixColors( const uint32_t first, const uint32_t second, const float part )
        {
            const uint32_t power = getAlpha( part );
            uint32_t result = 0;
            for ( const uint32_t shift : { 0U, 8U, 16U } ) {
                const uint32_t a = ( first >> shift ) & 255U;
                const uint32_t b = ( second >> shift ) & 255U;
                result |= ( ( a * ( 256 - power ) + b * power ) >> 8U ) << shift;
            }
            return result;
        }

        // From white-hot to almost black.
        uint32_t getFireColor( const float coldness )
        {
            if ( coldness < 0.25F ) {
                return mixColors( 0xFFFCE0, 0xFFE060, coldness * 4 );
            }
            if ( coldness < 0.6F ) {
                return mixColors( 0xFFE060, 0xF46414, ( coldness - 0.25F ) / 0.35F );
            }
            return mixColors( 0xF46414, 0x501008, ( coldness - 0.6F ) / 0.4F );
        }

        // ------------------------------------------------------------ Primitives

        void drawDot( EffectPainter & painter, const float x, const float y, const int32_t size, const uint32_t color, const float alpha )
        {
            if ( alpha > 0.02F ) {
                painter.drawBlock( static_cast<double>( x ) - size * 0.5, static_cast<double>( y ) - size * 0.5, size, size, color, getAlpha( alpha ) );
            }
        }

        void drawLine( EffectPainter & painter, const float fromX, const float fromY, const float toX, const float toY, const uint32_t color, const float alpha,
                       const int32_t size = 1 )
        {
            const int32_t steps = std::max( static_cast<int32_t>( std::max( std::fabs( toX - fromX ), std::fabs( toY - fromY ) ) ), 1 );
            for ( int32_t i = 0; i <= steps; ++i ) {
                const float part = static_cast<float>( i ) / static_cast<float>( steps );
                drawDot( painter, fromX + ( toX - fromX ) * part, fromY + ( toY - fromY ) * part, size, color, alpha );
            }
        }

        // The circle on the floor is an ellipse: it is seen from above at an angle.
        void drawRing( EffectPainter & painter, const float x, const float y, const float radiusX, const float radiusY, const uint32_t color, const float alpha,
                       const int32_t size = 1, const float fromAngle = 0, const float toAngle = pi * 2 )
        {
            if ( radiusX < 1 || alpha < 0.02F ) {
                return;
            }
            const int32_t steps = std::max( static_cast<int32_t>( std::fabs( toAngle - fromAngle ) * std::max( radiusX, radiusY ) / std::max( size * 0.8F, 1.0F ) ), 8 );
            for ( int32_t i = 0; i < steps; ++i ) {
                const float angle = fromAngle + ( toAngle - fromAngle ) * static_cast<float>( i ) / static_cast<float>( steps );
                drawDot( painter, x + std::cos( angle ) * radiusX, y + std::sin( angle ) * radiusY, size, color, alpha );
            }
        }

        // The trace of a blade: a crescent which is bright at its head and disappears at its tail.
        void drawSlash( EffectPainter & painter, const float x, const float y, const float radius, const float flatness, const float headAngle, const float length,
                        const float thickness, const uint32_t bright, const uint32_t color, const float alpha )
        {
            const int32_t steps = std::max( static_cast<int32_t>( std::fabs( length ) * radius ), 4 );
            for ( int32_t i = 0; i < steps; ++i ) {
                const float part = static_cast<float>( i ) / static_cast<float>( steps );
                const float angle = headAngle - length * part;
                // It is thick in the middle and sharp at both ends.
                const float width = thickness * std::sin( std::min( part * 1.25F + 0.08F, 1.0F ) * pi );
                const int32_t layers = std::max( static_cast<int32_t>( width ), 1 );
                for ( int32_t k = 0; k < layers; ++k ) {
                    const float distance = radius - static_cast<float>( k );
                    drawDot( painter, x + std::cos( angle ) * distance, y + std::sin( angle ) * distance * flatness, 1,
                             mixColors( bright, color, std::min( part * 1.6F + static_cast<float>( k ) / std::max( thickness, 1.0F ) * 0.6F, 1.0F ) ),
                             alpha * ( 1 - part * 0.75F ) );
                }
            }
        }

        struct Spray
        {
            int32_t count{ 10 };
            float distance{ 40 };
            // How high particles jump and where they start.
            float jump{ 20 };
            float height{ 20 };
            uint32_t first{ white };
            uint32_t second{ gold };
            int32_t size{ 2 };
            float angle{ 0 };
            // All directions by default.
            float spread{ pi * 2 };
        };

        void drawSpray( EffectPainter & painter, const float x, const float y, const Spray & spray, const uint32_t seed, const float progress )
        {
            for ( int32_t i = 0; i < spray.count; ++i ) {
                const float angle = spray.angle + ( getHash( seed, i * 4 ) - 0.5F ) * spray.spread;
                const float distance = spray.distance * ( 0.35F + 0.65F * getHash( seed, i * 4 + 1 ) ) * easeOut( progress );
                const float life = 0.6F + 0.4F * getHash( seed, i * 4 + 2 );
                const float part = progress / life;
                if ( part >= 1 ) {
                    continue;
                }
                const float height
                    = std::max( spray.height + spray.jump * ( 0.5F + getHash( seed, i * 4 + 3 ) ) * 4 * part * ( 1 - part ) - spray.height * part * part, 0.0F );
                drawDot( painter, x + std::cos( angle ) * distance, y + std::sin( angle ) * distance * 0.7F - height,
                         part > 0.65F ? std::max( spray.size - 1, 1 ) : spray.size, mixColors( spray.first, spray.second, part ), getFade( part, 0.6F ) );
            }
        }

        // A column of light from the sky.
        void drawPillar( EffectPainter & painter, const float x, const float y, const float halfWidth, const uint32_t color, const float alpha )
        {
            constexpr int32_t height{ 150 };
            const int32_t half = static_cast<int32_t>( halfWidth );
            for ( int32_t i = -half; i <= half; ++i ) {
                const float edge = 1 - std::fabs( static_cast<float>( i ) ) / ( halfWidth + 1 );
                for ( int32_t part = 0; part < 6; ++part ) {
                    const int32_t blockHeight = height / 6;
                    painter.drawBlock( static_cast<double>( x ) + i, static_cast<double>( y ) - ( part + 1 ) * blockHeight, 1, blockHeight,
                                       mixColors( color, white, edge * edge * 0.8F ), getAlpha( alpha * edge * ( 1.0F - static_cast<float>( part ) * 0.15F ) ) );
                }
            }
        }

        void drawBolt( EffectPainter & painter, const float fromX, const float fromY, const float toX, const float toY, const uint32_t seed, const uint32_t color,
                       const float alpha )
        {
            constexpr int32_t parts{ 9 };
            const float length = std::max( std::hypot( toX - fromX, toY - fromY ), 1.0F );
            const float sideX = -( toY - fromY ) / length;
            const float sideY = ( toX - fromX ) / length;
            float lastX = fromX;
            float lastY = fromY;
            for ( int32_t i = 1; i <= parts; ++i ) {
                const float part = static_cast<float>( i ) / parts;
                const float shift = i == parts ? 0.0F : ( getHash( seed, i ) - 0.5F ) * std::min( length * 0.24F, 26.0F );
                const float nextX = fromX + ( toX - fromX ) * part + sideX * shift;
                const float nextY = fromY + ( toY - fromY ) * part + sideY * shift;
                drawLine( painter, lastX, lastY, nextX, nextY, color, alpha * 0.55F, 4 );
                drawLine( painter, lastX, lastY, nextX, nextY, white, alpha, 2 );
                lastX = nextX;
                lastY = nextY;
            }
        }

        // Tongues of fire around a place.
        void drawTongues( EffectPainter & painter, const float x, const float y, const float radius, const int32_t count, const float height, const uint32_t seed,
                          const float time, const float alpha, const bool isRed = false )
        {
            for ( int32_t i = 0; i < count; ++i ) {
                const float angle = pi * 2 * static_cast<float>( i ) / static_cast<float>( count );
                const float centerX = x + std::cos( angle ) * radius;
                const float centerY = y + std::sin( angle ) * radius * 0.5F;
                const float size = height * ( 0.55F + 0.45F * std::sin( time * 14 + getHash( seed, i ) * 20 ) );
                for ( int32_t k = 0; k < static_cast<int32_t>( size ); ++k ) {
                    const float part = static_cast<float>( k ) / std::max( size, 1.0F );
                    const int32_t width = std::max( static_cast<int32_t>( ( 1 - part ) * 6 ), 1 );
                    const float wave = std::sin( time * 17 + static_cast<float>( k ) * 0.5F + static_cast<float>( i ) ) * 2 * part;
                    const uint32_t color = isRed ? mixColors( 0xFF7050, 0x780818, part ) : getFireColor( part * 0.9F );
                    painter.drawBlock( static_cast<double>( centerX + wave ) - width * 0.5, static_cast<double>( centerY ) - k, width, 1, color,
                                       getAlpha( alpha * ( 1 - part * 0.5F ) ) );
                }
            }
        }

        // ------------------------------------------------------------ Pictures

        // '.' is empty, 'o' is the outline, '#' is the first color, '+' is the second one, '*' is white.
        using Picture = std::vector<const char *>;

        void drawPicture( EffectPainter & painter, const Picture & picture, const float x, const float y, const float size, const uint32_t first, const uint32_t second,
                          const float alpha, const float widthPower = 1 )
        {
            if ( size < 0.2F || alpha < 0.02F || picture.empty() ) {
                return;
            }

            size_t columns = 0;
            while ( picture.front()[columns] != 0 ) {
                ++columns;
            }

            const float stepX = size * widthPower;
            const int32_t block = std::max( static_cast<int32_t>( std::ceil( size ) ), 1 );
            const int32_t blockWidth = std::max( static_cast<int32_t>( std::ceil( stepX ) ), 1 );
            const float left = x - static_cast<float>( columns ) * stepX / 2;
            const float top = y - static_cast<float>( picture.size() ) * size / 2;
            for ( size_t row = 0; row < picture.size(); ++row ) {
                for ( size_t column = 0; column < columns; ++column ) {
                    const char symbol = picture[row][column];
                    if ( symbol == '.' ) {
                        continue;
                    }
                    const uint32_t color = symbol == 'o' ? dark : ( symbol == '#' ? first : ( symbol == '+' ? second : white ) );
                    painter.drawBlock( static_cast<double>( left + static_cast<float>( column ) * stepX ), static_cast<double>( top + static_cast<float>( row ) * size ),
                                       blockWidth, block, color, getAlpha( alpha ) );
                }
            }
        }

        const Picture skullPicture{ "..ooooooo..", ".o*######o.", "o*########o", "o#ooo#ooo#o", "o#ooo#ooo#o", "o####o####o",
                                    ".o##ooo##o.", "..o#####o..", "..o#o#o#o..", "..o+o+o+o..", "...ooooo..." };
        const Picture eyePicture{ "....ooooo....", "..oo*****oo..", ".o**##+##**o.", "o***#ooo#***o",
                                  "o***#o*o#***o", ".o**##+##**o.", "..oo*****oo..", "....ooooo...." };
        const Picture maskPicture{ ".oo.....oo.", "o#o.....o#o", "o##ooooo##o", "o#########o", "o#oo###oo#o", "o#o*o#o*o#o",
                                   "o##oo#oo##o", "o####o####o", "o#ooooooo#o", ".o*o*o*o*o.", ".o#ooooo#o.", "..ooooooo.." };
        const Picture cloverPicture{ "...oo.oo...", "..o##o##o..", ".o#*###*#o.", "o###+#+###o", "o#*#+++#*#o", ".oo#+++#oo.",
                                     "o#*#+++#*#o", "o###+#+###o", ".o#*#o#*#o.", "..ooo+ooo..", ".....+o....", "......+o..." };
        const Picture heartPicture{ ".oo...oo.", "o##o.o##o", "o#*#o###o", "o*######o", "o#######o", ".o#####o.", "..o###o..", "...o#o...", "....o...." };
        const Picture crownPicture{ "o....o....o", "+o..o#o..o+", "o#o.o#o.o#o", "o##o###o##o", "o*########o", "o#*#+#+#+#o", "o*########o", "ooooooooooo" };
        const Picture coinPicture{ "..ooooo..", ".o#####o.", "o#*###+#o", "o*##o##+o", "o*#oo##+o", "o*##o##+o", "o*##o##+o", "o#*###+#o", ".o#####o.", "..ooooo.." };
        const Picture ankhPicture{ "...ooooo...", "..o#####o..", ".o##ooo##o.", ".o#o...o#o.", ".o#o...o#o.", ".o##o.o##o.", "..o##o##o..", "ooooo#ooooo",
                                   "o*########o", "oooo###oooo", "...o##+o...", "...o##+o...", "...o##+o...", "...o##+o...", "...ooooo..." };
        const Picture eggPicture{ "...oooo...", "..o####o..", ".o#**###o.", ".o#*####o.", "o#**####+o", "o#*#####+o",
                                  "o#######+o", "o######++o", ".o####++o.", "..o++++o..", "...oooo..." };
        const Picture starPicture{ "....o....", "...o*o...", "...o*o...", "ooo*#*ooo", "o*#####*o", ".o*###*o.", ".o*#*#*o.", "o*oo.oo*o", "oo.....oo" };
        const Picture gemPicture{ ".ooo.", "o*##o", "o###o", "o##+o", ".o+o.", "..o.." };
        const Picture shieldPicture{ "ooooooooo", "o*##o##+o", "o*##o##+o", "o*##o##+o", "ooooooooo", "o*##o##+o", "o*##o##+o", ".o##o##o.", "..o#o#o..", "...ooo..." };
        const Picture handPicture{ ".o.o.o.", "o#o#o#o", "o#o#o#o", "o#####o", ".o###o.", "..o#o..", "..o#o..", "..o#o..", "..o#o.." };
        const Picture arrowPicture{ "#...#....", ".#...#...", "..#...#..", "...#...#.", "..#...#..", ".#...#...", "#...#...." };

        const Appearance & getAppearance( const int32_t artifactId )
        {
            static const Appearance usual{ 0, PowerLook::SPARKLE, 520 };
            const auto iter = std::find_if( appearances.begin(), appearances.end(), [artifactId]( const Appearance & info ) { return info.artifactId == artifactId; } );
            return iter == appearances.end() ? usual : *iter;
        }

        // The color of small particles around the hero who carries this artifact. 0 means that there are none.
        uint32_t getAuraColor( const int32_t artifactId )
        {
            switch ( artifactId ) {
            case Artifact::EVERHOT_LAVA_ROCK:
            case Artifact::FIRE_CLOAK:
            case Artifact::DRAGON_SWORD:
                return orange;
            case Artifact::EVERCOLD_ICICLE:
            case Artifact::ENDLESS_POUCH_CRYSTAL:
            case Artifact::WHITE_PEARL:
                return iceBlue;
            case Artifact::LIGHTNING_ROD:
            case Artifact::THUNDER_MACE:
                return 0xC8D8FF;
            case Artifact::SNAKE_RING:
                return green;
            case Artifact::PENDANT_DEATH:
            case Artifact::FIZBIN_MISFORTUNE:
            case Artifact::BLACK_PEARL:
                return 0x6C3C8C;
            case Artifact::HOLY_PENDANT:
            case Artifact::ANKH:
                return yellow;
            default:
                return 0;
            }
        }
    }

    void PowerEffects::clear()
    {
        _effects.clear();
        _badges.clear();
        _isEyePresent = false;
        _areStarsPresent = false;
    }

    void PowerEffects::add( const int32_t itemId, const bool isOnHero, const float x, const float y, const float directionX, const float directionY, const bool isBad,
                            const float length )
    {
        const int32_t artifactId = getArtifactId( itemId );

        // The same power in several places at once has one picture only. Too many pictures would hide the fight.
        constexpr double badgePause{ 5 };
        const auto lastTime
            = std::find_if( _badgeTimes.begin(), _badgeTimes.end(), [itemId]( const std::pair<int32_t, double> & info ) { return info.first == itemId; } );
        const bool isShownRecently = lastTime != _badgeTimes.end() && _time - lastTime->second < badgePause;
        if ( lastTime == _badgeTimes.end() ) {
            _badgeTimes.emplace_back( itemId, _time );
        }
        else {
            lastTime->second = _time;
        }
        // These animations have a big picture at the same place.
        const PowerLook look = getAppearance( artifactId ).look;
        const bool hasOwnPicture = look == PowerLook::COIN_FLIP || look == PowerLook::COMPASS || look == PowerLook::ANKH;
        if ( !isShownRecently && !hasOwnPicture && _badges.size() < 5 ) {
            int32_t slot = 0;
            while ( std::any_of( _badges.begin(), _badges.end(), [slot]( const Badge & info ) { return info.slot == slot; } ) ) {
                ++slot;
            }
            _badges.push_back( { itemId, slot, 0 } );
        }

        constexpr size_t maxEffects{ 24 };
        if ( _effects.size() >= maxEffects ) {
            _effects.erase( _effects.begin() );
        }

        const Appearance & appearance = getAppearance( artifactId );
        Effect effect;
        effect.look = appearance.look;
        effect.itemId = itemId;
        effect.isOnHero = isOnHero;
        effect.isBad = isBad;
        effect.x = x;
        effect.y = y;
        effect.directionX = directionX;
        effect.directionY = directionY;
        effect.length = length;
        effect.seed = _nextSeed++;
        effect.duration = appearance.duration;
        _effects.push_back( effect );
    }

    void PowerEffects::update( const double deltaTime, const std::vector<OwnedItem> & items, const float heroX, const float heroY, const bool isHeroLookingLeft )
    {
        _time += deltaTime / 1000;
        _heroX = heroX;
        _heroY = heroY;

        for ( Effect & effect : _effects ) {
            effect.time += deltaTime;
        }
        _effects.erase( std::remove_if( _effects.begin(), _effects.end(), []( const Effect & effect ) { return effect.time >= effect.duration; } ), _effects.end() );

        constexpr double badgeDuration{ 800 };
        for ( Badge & badge : _badges ) {
            badge.time += deltaTime;
        }
        _badges.erase( std::remove_if( _badges.begin(), _badges.end(), []( const Badge & badge ) { return badge.time >= badgeDuration; } ), _badges.end() );

        // Things which are always visible.
        bool isEyeFound = false;
        bool areStarsFound = false;
        _auras.clear();
        for ( const OwnedItem & item : items ) {
            const int32_t artifactId = getArtifactId( item.itemId );
            if ( artifactId == Artifact::SEEING_EYE_PENDANT ) {
                isEyeFound = true;
            }
            else if ( artifactId == Artifact::SAILORS_ASTROLABE_MOBILITY ) {
                areStarsFound = true;
                _starsPlace = item.counter;
            }

            const uint32_t color = getAuraColor( artifactId );
            if ( color != 0 && _auras.size() < 4 && std::find( _auras.begin(), _auras.end(), color ) == _auras.end() ) {
                _auras.push_back( color );
            }
        }

        const float eyeTargetX = heroX + ( isHeroLookingLeft ? -26.0F : 26.0F );
        const float eyeTargetY = heroY - 58 + std::sin( static_cast<float>( _time ) * 2.6F ) * 4;
        const float eyeSpeed = _isEyePresent ? static_cast<float>( 1.0 - std::exp( -deltaTime / 190.0 ) ) : 1.0F;
        _eyeX += ( eyeTargetX - _eyeX ) * eyeSpeed;
        _eyeY += ( eyeTargetY - _eyeY ) * eyeSpeed;
        _isEyePresent = isEyeFound;

        // Stars move to the next place clockwise.
        const float starsTarget = static_cast<float>( _starsPlace ) * pi / 4;
        float difference = std::fmod( starsTarget - _starsAngle, pi * 2 );
        if ( difference > pi ) {
            difference -= pi * 2;
        }
        else if ( difference < -pi ) {
            difference += pi * 2;
        }
        _starsAngle += difference * ( _areStarsPresent ? static_cast<float>( 1.0 - std::exp( -deltaTime / 55.0 ) ) : 1.0F );
        _areStarsPresent = areStarsFound;
    }

    void PowerEffects::drawGround( EffectPainter & painter ) const
    {
        for ( const Effect & effect : _effects ) {
            _draw( painter, effect, true );
        }
    }

    void PowerEffects::drawAir( EffectPainter & painter ) const
    {
        const float time = static_cast<float>( _time );

        // Every aura has several small particles which slowly go up.
        for ( size_t i = 0; i < _auras.size(); ++i ) {
            for ( int32_t k = 0; k < 4; ++k ) {
                const int32_t index = static_cast<int32_t>( i ) * 8 + k;
                const float cycle = time * 0.7F + getHash( 77, index );
                const float part = cycle - std::floor( cycle );
                const uint32_t seed = static_cast<uint32_t>( std::floor( cycle ) ) * 16 + static_cast<uint32_t>( index );
                const float x = _heroX + ( getHash( seed, 1 ) - 0.5F ) * 38 + std::sin( time * 3 + static_cast<float>( index ) ) * 2;
                drawDot( painter, x, _heroY + feet - 4 - part * 46, part < 0.6F ? 2 : 1, _auras[i], std::min( part * 5, getFade( part, 0.5F ) ) * 0.85F );
            }
        }

        if ( _areStarsPresent ) {
            for ( const float shift : { 0.0F, pi } ) {
                // Places are tiles around the hero, so the way is a square with round corners.
                const auto getPlace = [this, shift]( const float delay, float & x, float & y ) {
                    const float angle = _starsAngle + shift - delay;
                    const float directionX = std::sin( angle );
                    const float directionY = -std::cos( angle );
                    const float radius = 48.0F / std::max( std::max( std::fabs( directionX ), std::fabs( directionY ) ), 0.8F );
                    x = _heroX + directionX * radius;
                    y = _heroY + directionY * radius - 14;
                };
                float x = 0;
                float y = 0;
                for ( int32_t i = 8; i > 0; --i ) {
                    getPlace( static_cast<float>( i ) * 0.07F, x, y );
                    drawDot( painter, x, y, i > 4 ? 1 : 2, mixColors( yellow, blue, static_cast<float>( i ) / 8 ), 0.7F - static_cast<float>( i ) * 0.07F );
                }
                getPlace( 0, x, y );
                drawPicture( painter, starPicture, x, y, 1.0F + 0.12F * std::sin( time * 9 + shift ), yellow, gold, 1 );
            }
        }

        for ( const Effect & effect : _effects ) {
            _draw( painter, effect, false );
        }

        if ( _isEyePresent ) {
            const bool isBlinking = std::fmod( _time, 3.1 ) < 0.12;
            const Picture closed{ ".............", ".............", ".............", "ooooooooooooo",
                                  ".oo#######oo.", "...ooooooo...", ".............", "............." };
            drawPicture( painter, isBlinking ? closed : eyePicture, _eyeX, _eyeY, 1, violet, blue, 1 );
        }

        for ( const Badge & badge : _badges ) {
            const float progress = static_cast<float>( badge.time / 800 );
            // The first one is in the middle, the next ones are at both sides.
            const float shift = badge.slot == 0 ? 0.0F : static_cast<float>( ( badge.slot + 1 ) / 2 ) * ( badge.slot % 2 == 0 ? -34.0F : 34.0F );
            const float size = popOut( progress / 0.22F );
            painter.drawItem( badge.itemId, static_cast<double>( _heroX + shift ), static_cast<double>( _heroY - 74 - easeOut( progress ) * 16 ), size,
                              getAlpha( getFade( progress, 0.62F ) ), getAlpha( 0.85F * ( 1 - getPart( progress, 0.05F, 0.3F ) ) ) );
        }
    }

    std::vector<EffectLight> PowerEffects::getLights() const
    {
        std::vector<EffectLight> lights;
        for ( const Effect & effect : _effects ) {
            const float progress = static_cast<float>( effect.time / effect.duration );
            const float power = ( 1 - progress ) * ( 1 - progress );
            const float x = effect.isOnHero ? _heroX : effect.x;
            const float y = effect.isOnHero ? _heroY : effect.y;

            const auto add = [&lights, x, y, power]( const float radius, const float r, const float g, const float b ) {
                lights.push_back( { x, y, radius, r * power, g * power, b * power } );
            };

            switch ( effect.look ) {
            case PowerLook::THUNDER:
                add( 200, 0.9F, 1.0F, 1.5F );
                break;
            case PowerLook::HOLY:
            case PowerLook::ANKH:
            case PowerLook::PEARL:
                add( 230, 1.2F, 1.05F, 0.6F );
                break;
            case PowerLook::FLAMES:
            case PowerLook::BREATH:
            case PowerLook::FIRE_RING:
            case PowerLook::BLAST:
            case PowerLook::SCROLL:
                add( 170, 1.1F, 0.55F, 0.2F );
                break;
            case PowerLook::ICE:
            case PowerLook::FROST_NOVA:
            case PowerLook::RAY:
                add( 170, 0.3F, 0.8F, 1.0F );
                break;
            case PowerLook::PLAGUE:
            case PowerLook::BITE:
            case PowerLook::RISE:
                add( 130, 0.2F, 0.7F, 0.15F );
                break;
            case PowerLook::MAGIC_CIRCLE:
            case PowerLook::RUNES:
            case PowerLook::STAFF:
            case PowerLook::EYE:
            case PowerLook::MASK:
            case PowerLook::CLOCK:
                add( 150, 0.45F, 0.4F, 1.0F );
                break;
            case PowerLook::RAGE:
            case PowerLook::CURSE:
                add( 110, 0.9F, 0.15F, 0.1F );
                break;
            default:
                add( 100, 0.6F, 0.5F, 0.25F );
                break;
            }
        }
        return lights;
    }

    void PowerEffects::_draw( EffectPainter & painter, const Effect & effect, const bool isGround ) const
    {
        const float t = static_cast<float>( effect.time / effect.duration );
        const float x = effect.isOnHero ? _heroX : effect.x;
        const float y = effect.isOnHero ? _heroY : effect.y;
        const float floorY = y + feet;
        const float bodyY = y + body;
        const float time = static_cast<float>( _time );
        const uint32_t seed = effect.seed;
        const bool hasDirection = std::fabs( effect.directionX ) + std::fabs( effect.directionY ) > 0.1F;
        const float angle = hasDirection ? std::atan2( effect.directionY, effect.directionX ) : 0.0F;

        // The floor is seen at an angle, so circles on it are flat.
        constexpr float flat{ 0.62F };

        const auto groundRing = [&painter, x, floorY]( const float radius, const uint32_t color, const float alpha, const int32_t size = 2 ) {
            drawRing( painter, x, floorY, radius, radius * flat, color, alpha, size );
        };
        const auto spray = [&painter, x, floorY, seed, t]( const Spray & info ) { drawSpray( painter, x, floorY, info, seed, t ); };

        switch ( effect.look ) {
        case PowerLook::BITE: {
            if ( isGround ) {
                break;
            }
            // Two pairs of fangs close and poison drops from them.
            const float gap = 26 * ( 1 - easeOut( t / 0.3F ) ) + 2;
            const float alpha = getFade( t, 0.5F );
            for ( const float side : { -9.0F, 9.0F } ) {
                for ( int32_t i = 0; i < 13; ++i ) {
                    const int32_t width = std::max( 6 - i / 2, 1 );
                    const uint32_t color = i > 9 ? green : bone;
                    painter.drawBlock( static_cast<double>( x + side ) - width * 0.5, static_cast<double>( bodyY - gap ) - 12 + i, width, 1, color, getAlpha( alpha ) );
                    painter.drawBlock( static_cast<double>( x + side * 0.6F ) - width * 0.5, static_cast<double>( bodyY + gap ) + 12 - i, width, 1, color,
                                       getAlpha( alpha ) );
                }
            }
            spray( { 12, 26, 14, 28, 0xC8FF70, darkGreen, 2 } );
            break;
        }
        case PowerLook::IMPACT: {
            if ( isGround ) {
                groundRing( 10 + easeOut( t ) * 34, 0xE8D8B0, getFade( t, 0.2F ) * 0.8F );
                break;
            }
            for ( int32_t i = 0; i < 10; ++i ) {
                const float ray = pi * 2 * ( static_cast<float>( i ) + 0.5F * getHash( seed, i ) ) / 10;
                const float to = 10 + easeOut( t * 1.4F ) * ( i % 2 == 0 ? 40.0F : 26.0F );
                const float from = to * std::min( t * 1.5F, 1.0F );
                drawLine( painter, x + std::cos( ray ) * from, bodyY + std::sin( ray ) * from, x + std::cos( ray ) * to, bodyY + std::sin( ray ) * to,
                          i % 2 == 0 ? white : gold, getFade( t, 0.4F ), 2 );
            }
            if ( hasDirection ) {
                for ( const float shift : { -9.0F, 0.0F, 9.0F } ) {
                    const float from = easeOut( t ) * 90;
                    const float sideX = x - effect.directionY * shift;
                    const float sideY = bodyY + effect.directionX * shift;
                    drawLine( painter, sideX + effect.directionX * from * 0.6F, sideY + effect.directionY * from * 0.6F, sideX + effect.directionX * from,
                              sideY + effect.directionY * from, 0xFFF4D0, getFade( t, 0.3F ) * 0.8F, 2 );
                }
            }
            break;
        }
        case PowerLook::GEMS: {
            if ( isGround ) {
                break;
            }
            constexpr std::array<uint32_t, 4> bright{ 0xFF5060, 0x50E070, 0x58A8FF, 0xFFDC50 };
            constexpr std::array<uint32_t, 4> deep{ 0xA01030, 0x187838, 0x2048C0, 0xB87810 };
            for ( int32_t i = 0; i < 8; ++i ) {
                const float ray = pi / 4 * static_cast<float>( i );
                const float distance = 12 + easeOut( t ) * 62;
                const size_t color = static_cast<size_t>( i ) % bright.size();
                const float gemX = x + std::cos( ray ) * distance;
                const float gemY = bodyY + 8 + std::sin( ray ) * distance * 0.8F;
                drawLine( painter, x + std::cos( ray ) * distance * 0.65F, bodyY + 8 + std::sin( ray ) * distance * 0.52F, gemX, gemY, bright[color],
                          getFade( t, 0.3F ) * 0.5F );
                drawPicture( painter, gemPicture, gemX, gemY, 1.3F, bright[color], deep[color], getFade( t, 0.7F ) );
            }
            break;
        }
        case PowerLook::CROSSHAIR: {
            if ( isGround ) {
                break;
            }
            const float radius = 44 - 30 * easeOut( t / 0.45F );
            const float alpha = getFade( t, 0.6F );
            const uint32_t color = t > 0.45F && t < 0.62F ? white : red;
            drawRing( painter, x, bodyY, radius, radius, color, alpha, 2 );
            for ( int32_t i = 0; i < 4; ++i ) {
                const float ray = pi / 2 * static_cast<float>( i ) + ( 1 - easeOut( t / 0.45F ) ) * 1.5F;
                drawLine( painter, x + std::cos( ray ) * ( radius - 5 ), bodyY + std::sin( ray ) * ( radius - 5 ), x + std::cos( ray ) * ( radius + 7 ),
                          bodyY + std::sin( ray ) * ( radius + 7 ), color, alpha, 2 );
            }
            drawDot( painter, x, bodyY, t > 0.45F ? 4 : 2, color, alpha );
            break;
        }
        case PowerLook::BACKSTAB: {
            if ( isGround ) {
                break;
            }
            // Two quick cuts.
            const float alpha = getFade( t, 0.45F );
            const float first = easeOut( t / 0.25F );
            const float second = easeOut( ( t - 0.18F ) / 0.25F );
            for ( int32_t width = 3; width > 0; --width ) {
                const uint32_t color = width == 1 ? white : violet;
                const float power = width == 1 ? alpha : alpha * 0.5F;
                drawLine( painter, x - 24, bodyY - 24, x - 24 + 48 * first, bodyY - 24 + 48 * first, color, power, width * 2 - 1 );
                if ( t > 0.18F ) {
                    drawLine( painter, x + 24, bodyY - 24, x + 24 - 48 * second, bodyY - 24 + 48 * second, color, power, width * 2 - 1 );
                }
            }
            break;
        }
        case PowerLook::RAGE:
            if ( isGround ) {
                groundRing( 24 + 6 * std::sin( t * 20 ), red, getFade( t, 0.5F ) * 0.8F );
            }
            else {
                drawTongues( painter, x, floorY, 22, 9, 40 * std::sin( std::min( t * 1.6F, 1.0F ) * pi * 0.9F + 0.2F ), seed, time, getFade( t, 0.5F ) * 0.75F, true );
            }
            break;
        case PowerLook::WIND:
        case PowerLook::SPEED: {
            const uint32_t color = effect.look == PowerLook::WIND ? 0xB8FFD8 : 0xFFF0B0;
            if ( isGround ) {
                groundRing( 12 + 22 * easeOut( t ), color, getFade( t, 0.2F ) * 0.6F, 1 );
                break;
            }
            for ( int32_t i = 0; i < 6; ++i ) {
                const float height = 4 + static_cast<float>( i ) * 9;
                const float shift = getHash( seed, i ) * 16;
                const float tail = 30 + 26 * easeOut( t ) + shift;
                const float head = 14 + shift * 0.5F + 20 * t;
                const float directionX = hasDirection ? effect.directionX : 1.0F;
                const float directionY = hasDirection ? effect.directionY : 0.0F;
                drawLine( painter, x - directionX * tail, floorY - height - directionY * tail, x - directionX * head, floorY - height - directionY * head, color,
                          getFade( t, 0.3F ) * 0.7F, i % 2 == 0 ? 2 : 1 );
            }
            if ( effect.look == PowerLook::WIND ) {
                drawPicture( painter, arrowPicture, x, y - 66 - 8 * t, 1.6F, color, color, getFade( t, 0.6F ) );
            }
            break;
        }
        case PowerLook::COINS:
        case PowerLook::MONEY:
        case PowerLook::MONEY_SHIELD: {
            if ( isGround ) {
                groundRing( 10 + 30 * easeOut( t ), gold, getFade( t, 0.2F ) * 0.6F );
                break;
            }
            if ( effect.look == PowerLook::MONEY_SHIELD ) {
                drawPicture( painter, shieldPicture, x, bodyY, 3.2F * popOut( t / 0.25F ), gold, darkGold, getFade( t, 0.45F ) * 0.8F );
            }
            const int32_t count = effect.look == PowerLook::MONEY_SHIELD ? 14 : 10;
            for ( int32_t i = 0; i < count; ++i ) {
                float coinX = 0;
                float coinY = 0;
                if ( effect.look == PowerLook::MONEY ) {
                    // Coins fly around the hero and gather in his hand.
                    const float ray = pi * 2 * static_cast<float>( i ) / static_cast<float>( count ) + t * 7;
                    const float radius = 34 * ( 1 - t * t );
                    coinX = x + std::cos( ray ) * radius;
                    coinY = bodyY + std::sin( ray ) * radius * 0.5F - 10 * t;
                }
                else {
                    const float ray = pi * 2 * getHash( seed, i );
                    const float distance = 44 * easeOut( t ) * ( 0.4F + 0.6F * getHash( seed, i + 40 ) );
                    coinX = x + std::cos( ray ) * distance;
                    coinY = floorY + std::sin( ray ) * distance * 0.5F - std::max( 20 + 190 * t * ( 0.75F - t ), 0.0F );
                }
                // Coins spin.
                const float spin = std::fabs( std::sin( t * 16 + static_cast<float>( i ) ) );
                const int32_t width = 1 + static_cast<int32_t>( spin * 5 );
                painter.drawBlock( static_cast<double>( coinX ) - width * 0.5 - 1, static_cast<double>( coinY ) - 4, width + 2, 8, dark,
                                   getAlpha( getFade( t, 0.7F ) * 0.8F ) );
                painter.drawBlock( static_cast<double>( coinX ) - width * 0.5, static_cast<double>( coinY ) - 3, width, 6,
                                   spin > 0.8F ? yellow : ( spin > 0.35F ? gold : darkGold ), getAlpha( getFade( t, 0.7F ) ) );
            }
            break;
        }
        case PowerLook::COIN_FLIP: {
            if ( isGround ) {
                break;
            }
            // Flies up, spins and shows its side.
            const float flight = std::min( t / 0.55F, 1.0F );
            const float coinY = y - 62 - 34 * 4 * flight * ( 1 - flight );
            const float spin = flight < 1 ? std::cos( flight * 22 ) : 1.0F;
            const uint32_t first = effect.isBad ? 0x9098A4 : gold;
            const uint32_t second = effect.isBad ? 0x505864 : darkGold;
            const float size = flight < 1 ? 1.6F : 1.6F + 0.9F * ( 1 - getPart( t, 0.55F, 0.75F ) );
            drawPicture( painter, coinPicture, x, coinY, size, first, second, getFade( t, 0.82F ), std::max( std::fabs( spin ), 0.15F ) );
            if ( flight >= 1 && !effect.isBad ) {
                const float burst = getPart( t, 0.55F, 1 );
                for ( int32_t i = 0; i < 8; ++i ) {
                    const float ray = pi / 4 * static_cast<float>( i );
                    drawLine( painter, x + std::cos( ray ) * ( 12 + 14 * burst ), coinY + std::sin( ray ) * ( 12 + 14 * burst ),
                              x + std::cos( ray ) * ( 18 + 20 * burst ), coinY + std::sin( ray ) * ( 18 + 20 * burst ), yellow, 1 - burst, 2 );
                }
            }
            break;
        }
        case PowerLook::COMPASS: {
            if ( isGround ) {
                for ( const float delay : { 0.0F, 0.18F, 0.36F } ) {
                    const float part = getPart( t, delay, delay + 0.6F );
                    groundRing( 260 * easeOut( part ), 0xFFE090, part > 0 ? ( 1 - part ) * 0.9F : 0.0F );
                }
                break;
            }
            const float alpha = getFade( t, 0.7F );
            const float radius = 24 * popOut( t / 0.2F );
            const float needle = -pi / 2 + ( 1 - easeOut( t * 1.3F ) ) * 16;
            drawRing( painter, x, y - 78, radius, radius, dark, alpha, 5 );
            drawRing( painter, x, y - 78, radius, radius, gold, alpha, 3 );
            drawLine( painter, x, y - 78, x + std::cos( needle ) * radius * 0.8F, y - 78 + std::sin( needle ) * radius * 0.8F, red, alpha, 3 );
            drawLine( painter, x, y - 78, x - std::cos( needle ) * radius * 0.8F, y - 78 - std::sin( needle ) * radius * 0.8F, white, alpha, 3 );
            break;
        }
        case PowerLook::SHOCKWAVE:
            if ( isGround ) {
                for ( const float delay : { 0.0F, 0.15F, 0.3F } ) {
                    const float part = getPart( t, delay, 1 );
                    groundRing( 14 + 116 * easeOut( part ), delay < 0.1F ? white : 0x90C8FF, ( 1 - part ) * 0.95F, delay < 0.1F ? 4 : 2 );
                }
            }
            else {
                spray( { 22, 110, 12, 4, 0xE0F0FF, 0x5080C0, 2 } );
            }
            break;
        case PowerLook::THORNS: {
            if ( isGround ) {
                break;
            }
            const float length = 34 * ( t < 0.25F ? easeOut( t * 4 ) : getFade( t, 0.4F ) );
            for ( int32_t i = 0; i < 12; ++i ) {
                const float ray = pi * 2 * static_cast<float>( i ) / 12;
                for ( int32_t width = 5; width > 0; width -= 2 ) {
                    const float reach = 8 + length * ( 1 - static_cast<float>( width - 1 ) * 0.17F );
                    drawLine( painter, x + std::cos( ray ) * 8, bodyY + std::sin( ray ) * 8, x + std::cos( ray ) * reach, bodyY + std::sin( ray ) * reach,
                              width == 1 ? white : ( width == 3 ? steel : 0x586070 ), getFade( t, 0.6F ), width );
                }
            }
            break;
        }
        case PowerLook::RUNES:
        case PowerLook::STAFF: {
            const uint32_t color = effect.look == PowerLook::RUNES ? blue : violet;
            if ( isGround ) {
                groundRing( 26, color, getFade( t, 0.5F ) );
                groundRing( 20, mixColors( color, white, 0.5F ), getFade( t, 0.5F ) * 0.7F, 1 );
                break;
            }
            // Small signs go up around the hero.
            for ( int32_t i = 0; i < 8; ++i ) {
                const float ray = pi / 4 * static_cast<float>( i ) + t * 4;
                const float signX = x + std::cos( ray ) * 26;
                const float signY = floorY + std::sin( ray ) * 26 * flat - 62 * easeOut( t );
                const float alpha = getFade( t, 0.5F ) * ( std::sin( ray ) < 0 ? 0.5F : 1.0F );
                const int32_t kind = static_cast<int32_t>( getHash( seed, i ) * 3 );
                drawLine( painter, signX, signY - 4, signX, signY + 4, white, alpha, 1 );
                drawLine( painter, signX - 3, signY - ( kind == 0 ? 4.0F : 0.0F ), signX + 3, signY + ( kind == 1 ? 4.0F : 0.0F ), color, alpha, 2 );
                drawLine( painter, signX - ( kind == 2 ? 3.0F : 0.0F ), signY + 4, signX + 3, signY + 4, color, alpha, 1 );
            }
            if ( effect.look == PowerLook::STAFF ) {
                for ( const float side : { 0.0F, pi } ) {
                    const float ray = t * 10 + side;
                    drawDot( painter, x + std::cos( ray ) * ( 10 + 40 * t ), bodyY + std::sin( ray ) * ( 10 + 40 * t ) * 0.6F, 6, violet, getFade( t, 0.6F ) * 0.6F );
                    drawDot( painter, x + std::cos( ray ) * ( 10 + 40 * t ), bodyY + std::sin( ray ) * ( 10 + 40 * t ) * 0.6F, 3, white, getFade( t, 0.6F ) );
                }
            }
            break;
        }
        case PowerLook::MAGIC_CIRCLE:
            if ( isGround ) {
                const float radius = 58 * popOut( t / 0.3F );
                const float alpha = getFade( t, 0.5F );
                groundRing( radius, violet, alpha, 3 );
                groundRing( radius * 0.82F, blue, alpha );
                // A star with 8 rays turns inside of the circle.
                for ( int32_t i = 0; i < 8; ++i ) {
                    const float from = pi / 4 * static_cast<float>( i ) + t * 1.6F;
                    const float to = from + pi * 3 / 4;
                    drawLine( painter, x + std::cos( from ) * radius * 0.8F, floorY + std::sin( from ) * radius * 0.8F * flat, x + std::cos( to ) * radius * 0.8F,
                              floorY + std::sin( to ) * radius * 0.8F * flat, 0xD0A0FF, alpha * 0.8F );
                }
            }
            else {
                spray( { 16, 60, 40, 6, white, violet, 2 } );
            }
            break;
        case PowerLook::PLAGUE:
        case PowerLook::BONES: {
            const bool isPlague = effect.look == PowerLook::PLAGUE;
            if ( isGround ) {
                groundRing( 150 * easeOut( t ), isPlague ? green : bone, ( 1 - t ) * 0.8F, 3 );
                break;
            }
            if ( isPlague ) {
                for ( int32_t i = 0; i < 26; ++i ) {
                    const float ray = pi * 2 * getHash( seed, i );
                    const float distance = 130 * easeOut( t ) * getHash( seed, i + 50 );
                    drawDot( painter, x + std::cos( ray ) * distance, floorY + std::sin( ray ) * distance * flat - 26 * t, 5 - static_cast<int32_t>( t * 4 ),
                             i % 3 == 0 ? 0xB8F060 : darkGreen, ( 1 - t ) * 0.6F );
                }
            }
            else {
                spray( { 22, 90, 30, 20, bone, 0x807860, 3 } );
            }
            drawPicture( painter, skullPicture, x, bodyY - 26 * easeOut( t ), 2.4F * popOut( t / 0.25F ), isPlague ? 0xA8F070 : bone, isPlague ? darkGreen : 0xA89878,
                         getFade( t, 0.5F ) * 0.95F );
            break;
        }
        case PowerLook::MASK:
            if ( isGround ) {
                groundRing( 150 * easeOut( t ), violet, ( 1 - t ) * 0.8F, 3 );
            }
            else {
                drawPicture( painter, maskPicture, x + std::sin( t * 50 ) * 2 * ( 1 - t ), bodyY - 18, 1.5F + 3.6F * easeOut( t ), 0xB03050, 0x501028,
                             getFade( t, 0.25F ) * 0.85F );
            }
            break;
        case PowerLook::FLAMES:
            if ( isGround ) {
                break;
            }
            drawTongues( painter, x, floorY - 2, 13, 7, 46 * std::sin( std::min( t * 1.3F + 0.15F, 1.0F ) * pi ), seed, time, getFade( t, 0.6F ) * 0.9F );
            spray( { 12, 26, 44, 10, yellow, 0xC03008, 2 } );
            break;
        case PowerLook::FIRE_RING:
            if ( isGround ) {
                groundRing( 20 + 46 * easeOut( t ), orange, getFade( t, 0.4F ), 4 );
            }
            else {
                drawTongues( painter, x, floorY, 20 + 46 * easeOut( t ), 18, 34 * ( 1 - t ), seed, time, getFade( t, 0.5F ) * 0.85F );
            }
            break;
        case PowerLook::CLOVER:
            if ( !isGround ) {
                drawPicture( painter, cloverPicture, x, bodyY - 24 * easeOut( t ), 2.2F * popOut( t / 0.25F ), green, darkGreen, getFade( t, 0.6F ), std::cos( t * 5 ) );
                spray( { 14, 40, 30, 24, 0xD0FFA0, green, 2 } );
            }
            break;
        case PowerLook::HEARTS:
            if ( isGround ) {
                groundRing( 30 * easeOut( t ), 0xFF90A0, getFade( t, 0.3F ) );
                break;
            }
            for ( int32_t i = 0; i < 7; ++i ) {
                const float delay = static_cast<float>( i ) * 0.07F;
                const float part = getPart( t, delay, delay + 0.55F );
                if ( part > 0 && part < 1 ) {
                    drawPicture( painter, heartPicture, x + ( getHash( seed, i ) - 0.5F ) * 50 + std::sin( part * 9 + static_cast<float>( i ) ) * 4,
                                 floorY - 8 - part * 72, i % 3 == 0 ? 1.7F : 1.0F, 0xFF4058, 0xA01028, getFade( part, 0.6F ) );
                }
            }
            break;
        case PowerLook::FROST_NOVA:
            if ( isGround ) {
                groundRing( 150 * easeOut( t ), iceBlue, ( 1 - t ), 4 );
                groundRing( 120 * easeOut( t ), white, ( 1 - t ) * 0.6F, 1 );
                break;
            }
            for ( int32_t i = 0; i < 16; ++i ) {
                const float ray = pi / 8 * static_cast<float>( i );
                const float distance = 140 * easeOut( t ) * ( i % 2 == 0 ? 1.0F : 0.68F );
                drawPicture( painter, gemPicture, x + std::cos( ray ) * distance, floorY + std::sin( ray ) * distance * flat - 6, 1.5F, iceBlue, blue,
                             getFade( t, 0.6F ) );
            }
            break;
        case PowerLook::ICE:
            if ( isGround ) {
                groundRing( 26 * easeOut( t * 2 ), iceBlue, getFade( t, 0.6F ), 3 );
                break;
            }
            // Crystals grow from the floor.
            for ( int32_t i = 0; i < 9; ++i ) {
                const float side = ( static_cast<float>( i ) - 4 ) / 4;
                const float height = ( 44 - 20 * std::fabs( side ) + 10 * getHash( seed, i ) ) * popOut( t * 3.4F - getHash( seed, i + 20 ) * 0.4F );
                const float baseX = x + side * 24;
                for ( int32_t k = 0; k < static_cast<int32_t>( height ); ++k ) {
                    const float part = static_cast<float>( k ) / std::max( height, 1.0F );
                    const int32_t width = std::max( static_cast<int32_t>( ( 1 - part ) * 8 ), 1 );
                    const double left = static_cast<double>( baseX + side * 12 * part ) - width * 0.5;
                    painter.drawBlock( left, static_cast<double>( floorY ) - k, width, 1, 0x60B8E8, getAlpha( getFade( t, 0.65F ) * 0.8F ) );
                    painter.drawBlock( left, static_cast<double>( floorY ) - k, std::max( width / 3, 1 ), 1, white, getAlpha( getFade( t, 0.65F ) * 0.9F ) );
                }
            }
            break;
        case PowerLook::THUNDER: {
            if ( isGround ) {
                groundRing( 12 + 36 * easeOut( t ), 0xB0C8FF, getFade( t, 0.3F ), 3 );
                break;
            }
            // The bolt changes its shape several times.
            const float alpha = getFade( t, 0.35F );
            const uint32_t shape = seed * 8 + static_cast<uint32_t>( t * 6 );
            drawBolt( painter, x + ( getHash( seed, 90 ) - 0.5F ) * 70, y - 190, x, floorY - 4, shape, 0x7098FF, alpha );
            drawBolt( painter, x, floorY - 4, x + 30, floorY - 22, shape + 100, 0x7098FF, alpha * 0.8F );
            drawBolt( painter, x, floorY - 4, x - 30, floorY - 18, shape + 200, 0x7098FF, alpha * 0.8F );
            spray( { 14, 44, 26, 4, white, blue, 2 } );
            break;
        }
        case PowerLook::BOW: {
            if ( isGround ) {
                break;
            }
            // The bow appears in front of the hero, its string goes back at once.
            const float alpha = getFade( t, 0.45F );
            const float centerX = x + effect.directionX * 8;
            const float centerY = bodyY + effect.directionY * 8;
            for ( const int32_t size : { 5, 3 } ) {
                drawRing( painter, centerX, centerY, 24, 24, size == 5 ? dark : gold, alpha, size, angle - 1.2F, angle + 1.2F );
            }
            const float pull = -14 * ( 1 - easeOut( t / 0.3F ) );
            const float topX = centerX + std::cos( angle - 1.2F ) * 24;
            const float topY = centerY + std::sin( angle - 1.2F ) * 24;
            const float bottomX = centerX + std::cos( angle + 1.2F ) * 24;
            const float bottomY = centerY + std::sin( angle + 1.2F ) * 24;
            const float handX = ( topX + bottomX ) / 2 + effect.directionX * pull;
            const float handY = ( topY + bottomY ) / 2 + effect.directionY * pull;
            drawLine( painter, topX, topY, handX, handY, white, alpha );
            drawLine( painter, bottomX, bottomY, handX, handY, white, alpha );
            break;
        }
        case PowerLook::WHIRL: {
            // One quick turn around the hero.
            const float head = angle + t * pi * 2.6F;
            const float length = std::min( t * 12, 3.6F );
            const bool isBehind = std::sin( head ) < 0;
            if ( isGround == isBehind ) {
                drawSlash( painter, x, bodyY + 14, 56, flat, head, length, 11, white, 0xD08040, getFade( t, 0.55F ) );
            }
            break;
        }
        case PowerLook::BLADE: {
            if ( isGround ) {
                break;
            }
            // A blade of light goes through 3 tiles.
            const float length = 156 * easeOut( t / 0.4F );
            const float alpha = getFade( t, 0.4F );
            const float tail = 150 * getPart( t, 0.4F, 1 );
            const int32_t steps = static_cast<int32_t>( length );
            for ( int32_t i = static_cast<int32_t>( tail ); i < steps; ++i ) {
                const float part = static_cast<float>( i ) / 156;
                const int32_t width = std::max( static_cast<int32_t>( 13 * std::sin( std::min( part * 1.1F + 0.1F, 1.0F ) * pi ) ), 1 );
                const float pointX = x + effect.directionX * ( 10 + static_cast<float>( i ) );
                const float pointY = bodyY + 6 + effect.directionY * ( 10 + static_cast<float>( i ) );
                const float sideX = std::fabs( effect.directionY );
                const float sideY = std::fabs( effect.directionX );
                for ( int32_t k = -width / 2; k <= width / 2; ++k ) {
                    const float edge = std::fabs( static_cast<float>( k ) ) / ( static_cast<float>( width ) / 2 + 1 );
                    drawDot( painter, pointX + sideX * static_cast<float>( k ), pointY + sideY * static_cast<float>( k ), 1, mixColors( white, 0x50A0FF, edge * 1.2F ),
                             alpha * ( 1 - edge * 0.5F ) );
                }
            }
            break;
        }
        case PowerLook::RAY: {
            // The ray starts at the hero and ends at the wall, the effect knows where it ends.
            const bool isBurning = getArtifactId( effect.itemId ) == Artifact::SUPERIOR_SCROLL;
            const uint32_t color = isBurning ? orange : iceBlue;
            const float full = effect.length * 48;
            const float alpha = getFade( t, 0.3F );
            const float width = 11 * ( 1 - t * 0.7F ) + 1.5F * std::sin( time * 60 );
            const bool isHorizontal = std::fabs( effect.directionX ) > 0.5F;
            const float startX = effect.x - effect.directionX * ( full - 14 );
            const float startY = effect.y - effect.directionY * ( full - 14 );
            const auto drawBeam = [&painter, &effect, isHorizontal, startX, startY]( const float shift, const float thickness, const uint32_t rgb, const float power ) {
                const float left = std::min( startX, effect.x );
                const float top = std::min( startY, effect.y ) + shift;
                const int32_t length = static_cast<int32_t>( std::fabs( effect.x - startX ) + std::fabs( effect.y - startY ) );
                const int32_t size = std::max( static_cast<int32_t>( thickness ), 1 );
                painter.drawBlock( static_cast<double>( left ) - ( isHorizontal ? 0 : size / 2 ), static_cast<double>( top ) - ( isHorizontal ? size / 2 : 0 ),
                                   isHorizontal ? length : size, isHorizontal ? size : length, rgb, getAlpha( power ) );
            };
            if ( isGround ) {
                // The light on the floor.
                drawBeam( feet, width * 3.2F, color, alpha * 0.25F );
                break;
            }
            drawBeam( body + 6, width * 2.2F, color, alpha * 0.35F );
            drawBeam( body + 6, width * 1.3F, mixColors( color, white, 0.4F ), alpha * 0.7F );
            drawBeam( body + 6, width * 0.5F, white, alpha );
            // Sparks where it hits the wall and along the way.
            for ( int32_t i = 0; i < 26; ++i ) {
                const float place = getHash( seed, i );
                const float side = ( getHash( seed, i + 50 ) - 0.5F ) * 60 * easeOut( t );
                drawDot( painter, startX + ( effect.x - startX ) * place + ( isHorizontal ? 0.0F : side ),
                         startY + ( effect.y - startY ) * place + body + 6 + ( isHorizontal ? side : 0.0F ), 2, i % 3 == 0 ? white : color, getFade( t, 0.4F ) );
            }
            break;
        }
        case PowerLook::TORNADO: {
            // Three rings of wind around the hero, two tiles wide.
            for ( int32_t i = 0; i < 3; ++i ) {
                const float head = angle + t * pi * 4 + static_cast<float>( i ) * pi * 2 / 3;
                const bool isBehind = std::sin( head ) < 0;
                if ( isGround == isBehind ) {
                    const float radius = ( 60 + 26 * static_cast<float>( i ) ) * ( 0.5F + 0.5F * easeOut( t * 2 ) );
                    drawSlash( painter, x, bodyY + 18 - static_cast<float>( i ) * 5, radius, flat, head, std::min( t * 10, 3.4F ), 10, white, 0x9FB4C8,
                               getFade( t, 0.5F ) );
                }
            }
            if ( isGround ) {
                spray( { 20, 120, 16, 6, steel, 0x706050, 2 } );
            }
            break;
        }
        case PowerLook::DOUBLE_SLASH: {
            if ( isGround ) {
                break;
            }
            for ( int32_t i = 0; i < 2; ++i ) {
                const float part = getPart( t, static_cast<float>( i ) * 0.32F, 0.68F + static_cast<float>( i ) * 0.32F );
                if ( part <= 0 || part >= 1 ) {
                    continue;
                }
                const float side = i == 0 ? 1.0F : -1.0F;
                const float centerX = x + effect.directionX * 16;
                const float centerY = bodyY + 4 + effect.directionY * 16;
                drawSlash( painter, centerX, centerY, 36 + static_cast<float>( i ) * 6, 1, angle + side * ( easeOut( part * 1.6F ) * 2.6F - 1.3F ),
                           side * std::min( part * 5, 2.2F ), 9, white, i == 0 ? gold : orange, getFade( part, 0.5F ) );
            }
            break;
        }
        case PowerLook::BREATH: {
            if ( isGround ) {
                break;
            }
            // Fire flies forward and spreads.
            for ( int32_t i = 0; i < 150; ++i ) {
                const float delay = getHash( seed, i ) * 0.45F;
                const float part = getPart( t, delay, delay + 0.55F );
                if ( part <= 0 || part >= 1 ) {
                    continue;
                }
                const float distance = 14 + 250 * easeOut( part ) * ( 0.8F + 0.2F * getHash( seed, i + 100 ) );
                const float shift = ( getHash( seed, i + 200 ) - 0.5F ) * ( 8 + distance * 0.22F );
                const int32_t size = 4 + static_cast<int32_t>( 10 * std::sin( part * pi ) );
                drawDot( painter, x + effect.directionX * distance - effect.directionY * shift,
                         bodyY + 10 + effect.directionY * distance + effect.directionX * shift - 10 * part, size, getFireColor( part + getHash( seed, i + 300 ) * 0.15F ),
                         getFade( part, 0.55F ) * 0.9F );
            }
            break;
        }
        case PowerLook::CHAIN: {
            if ( isGround ) {
                break;
            }
            // Bright threads look for other enemies.
            for ( int32_t i = -1; i <= 1; ++i ) {
                const float ray = angle + static_cast<float>( i ) * 0.75F;
                const float length = 78 * easeOut( t * 1.8F );
                const uint32_t shape = seed * 8 + static_cast<uint32_t>( t * 7 ) + static_cast<uint32_t>( ( i + 1 ) * 50 );
                drawBolt( painter, x + effect.directionX * 14, bodyY + 6 + effect.directionY * 14, x + std::cos( ray ) * length, bodyY + 6 + std::sin( ray ) * length,
                          shape, violet, getFade( t, 0.35F ) * 0.8F );
            }
            break;
        }
        case PowerLook::EYE: {
            if ( isGround ) {
                break;
            }
            const float radius = 8 + 18 * easeOut( t );
            drawRing( painter, _eyeX, _eyeY, radius, radius, violet, 1 - t, 2 );
            for ( int32_t i = 0; i < 6; ++i ) {
                const float ray = pi / 3 * static_cast<float>( i ) + t * 3;
                drawLine( painter, _eyeX + std::cos( ray ) * 9, _eyeY + std::sin( ray ) * 9, _eyeX + std::cos( ray ) * ( 9 + 12 * ( 1 - t ) ),
                          _eyeY + std::sin( ray ) * ( 9 + 12 * ( 1 - t ) ), white, 1 - t );
            }
            break;
        }
        case PowerLook::STAR:
            if ( isGround ) {
                groundRing( 34 * easeOut( t ), yellow, 1 - t );
            }
            else {
                drawPicture( painter, starPicture, x, bodyY, 1.5F + 3 * easeOut( t ), yellow, gold, getFade( t, 0.2F ) * 0.9F );
                spray( { 14, 40, 20, 24, white, gold, 2 } );
            }
            break;
        case PowerLook::RISE:
            if ( isGround ) {
                // A dark hole from which the dead return.
                const float radius = 28 * std::min( t * 5, 1.0F ) * getFade( t, 0.8F );
                for ( int32_t row = -17; row <= 17; ++row ) {
                    const float part = static_cast<float>( row ) / std::max( radius * flat, 1.0F );
                    if ( std::fabs( part ) < 1 ) {
                        const int32_t half = static_cast<int32_t>( radius * std::sqrt( 1 - part * part ) );
                        painter.drawBlock( static_cast<double>( x ) - half, static_cast<double>( floorY ) + row, half * 2, 1, 0x0C0410, 220 );
                    }
                }
                groundRing( radius, 0x70F080, getFade( t, 0.7F ) );
            }
            else {
                drawPillar( painter, x, floorY, 15 * std::sin( t * pi ), 0x40C050, 0.5F * getFade( t, 0.6F ) );
                const float height = 26 * std::sin( std::min( t * 1.4F, 1.0F ) * pi );
                for ( const float side : { -19.0F, 19.0F } ) {
                    drawPicture( painter, handPicture, x + side, floorY + 6 - height, 1.6F, bone, 0xA89878, t < 0.7F ? 1.0F : 0.0F );
                }
            }
            break;
        case PowerLook::CURSE:
            if ( isGround ) {
                // The circle closes around the hero.
                groundRing( 12 + 60 * ( 1 - easeOut( t ) ), darkRed, getFade( t, 0.6F ), 4 );
                groundRing( 12 + 44 * ( 1 - easeOut( t ) ), red, getFade( t, 0.6F ) );
            }
            else if ( effect.isBad ) {
                drawPicture( painter, skullPicture, x, bodyY - 12, 2.6F * popOut( t / 0.25F ), 0xF05040, darkRed, getFade( t, 0.4F ) * 0.9F );
            }
            else {
                drawTongues( painter, x, floorY, 18, 8, 34 * ( 1 - t ), seed, time, getFade( t, 0.4F ) * 0.7F, true );
            }
            break;
        case PowerLook::PEARL:
        case PowerLook::HOLY: {
            const uint32_t color = effect.look == PowerLook::HOLY ? gold : 0xC8E0FF;
            if ( isGround ) {
                groundRing( ( effect.look == PowerLook::HOLY ? 230.0F : 60.0F ) * easeOut( t ), color, 1 - t, 4 );
                groundRing( ( effect.look == PowerLook::HOLY ? 200.0F : 48.0F ) * easeOut( t ), white, ( 1 - t ) * 0.7F );
            }
            else {
                drawPillar( painter, x, floorY, 26 * std::sin( std::min( t * 1.5F, 1.0F ) * pi * 0.8F + 0.2F ), color, 0.6F * getFade( t, 0.4F ) );
                spray( { 18, 34, 60, 10, white, color, 2 } );
            }
            break;
        }
        case PowerLook::BLAST:
        case PowerLook::SCROLL:
            if ( isGround ) {
                groundRing( 110 * easeOut( t ), orange, 1 - t, 5 );
                groundRing( 90 * easeOut( t ), yellow, ( 1 - t ) * 0.8F, 2 );
                if ( effect.look == PowerLook::SCROLL ) {
                    // Signs from the scroll burn on the floor.
                    const float radius = 34;
                    for ( int32_t i = 0; i < 5; ++i ) {
                        const float from = pi * 2 / 5 * static_cast<float>( i ) - pi / 2;
                        const float to = from + pi * 4 / 5;
                        drawLine( painter, x + std::cos( from ) * radius, floorY + std::sin( from ) * radius * flat, x + std::cos( to ) * radius,
                                  floorY + std::sin( to ) * radius * flat, getFireColor( t ), getFade( t, 0.5F ), 2 );
                    }
                }
            }
            else {
                spray( { 26, 90, 34, 16, 0xFFFCE0, 0xB02008, 3 } );
            }
            break;
        case PowerLook::CLOCK: {
            const bool isHourglass = getArtifactId( effect.itemId ) == Artifact::ENCHANTED_HOURGLASS;
            const uint32_t color = isHourglass ? 0x90A8FF : gold;
            if ( isGround ) {
                // The dial lies on the floor and the time stops in a big circle.
                const float radius = 62 * popOut( t / 0.25F );
                const float alpha = getFade( t, 0.55F );
                groundRing( radius, color, alpha, 3 );
                for ( int32_t i = 0; i < 12; ++i ) {
                    const float ray = pi / 6 * static_cast<float>( i );
                    drawLine( painter, x + std::cos( ray ) * radius * 0.8F, floorY + std::sin( ray ) * radius * 0.8F * flat, x + std::cos( ray ) * radius * 0.94F,
                              floorY + std::sin( ray ) * radius * 0.94F * flat, white, alpha, i % 3 == 0 ? 3 : 1 );
                }
                // Hands become slower and stop.
                const float turn = easeOut( t * 1.7F );
                const float minute = -pi / 2 + turn * 14;
                const float hour = -pi / 2 + turn * 2.4F;
                drawLine( painter, x, floorY, x + std::cos( minute ) * radius * 0.74F, floorY + std::sin( minute ) * radius * 0.74F * flat, white, alpha, 2 );
                drawLine( painter, x, floorY, x + std::cos( hour ) * radius * 0.48F, floorY + std::sin( hour ) * radius * 0.48F * flat, color, alpha, 3 );
                groundRing( 300 * easeOut( t ), 0xB0C0E8, ( 1 - t ) * 0.8F, 3 );
            }
            break;
        }
        case PowerLook::BUBBLE: {
            const int32_t artifactId = getArtifactId( effect.itemId );
            const uint32_t color = artifactId == Artifact::ULTIMATE_SHIELD ? gold : ( artifactId == Artifact::ULTIMATE_WAND ? violet : 0x60B0FF );
            const float size = popOut( t / 0.22F );
            const float alpha = getFade( t, 0.35F );
            if ( isGround ) {
                groundRing( 32 * size, color, alpha, 2 );
                break;
            }
            // A transparent sphere, a wave of light goes through its cells.
            const float radiusX = 32 * size;
            const float radiusY = 42 * size;
            const float wave = -1.2F + 2.8F * t;
            for ( int32_t row = static_cast<int32_t>( -radiusY ); row <= static_cast<int32_t>( radiusY ); row += 2 ) {
                for ( int32_t column = static_cast<int32_t>( -radiusX ); column <= static_cast<int32_t>( radiusX ); column += 2 ) {
                    const float partX = static_cast<float>( column ) / radiusX;
                    const float partY = static_cast<float>( row ) / radiusY;
                    const float distance = partX * partX + partY * partY;
                    if ( distance > 1 ) {
                        continue;
                    }
                    const bool isCell = ( row + 100 ) % 12 < 2 || ( column + ( ( row + 100 ) / 12 % 2 ) * 7 + 98 ) % 14 < 2;
                    const float shine = std::max( 1 - std::fabs( partX * 0.6F + partY - wave ) * 3, 0.0F );
                    const float power = distance * distance * 0.55F + ( isCell ? 0.16F : 0.0F ) + shine * 0.5F;
                    painter.drawBlock( static_cast<double>( x ) + column, static_cast<double>( bodyY ) + row, 2, 2,
                                       mixColors( color, white, shine * 0.8F + distance * 0.2F ), getAlpha( power * alpha ) );
                }
            }
            break;
        }
        case PowerLook::CROWN: {
            if ( isGround ) {
                groundRing( 34 * easeOut( t ), 0xFF90D0, 1 - t );
                break;
            }
            // The crown falls on the head.
            const float fall = std::min( t / 0.3F, 1.0F );
            const float bounce = t > 0.3F ? 7 * std::fabs( std::sin( ( t - 0.3F ) * 16 ) ) * std::max( 1 - ( t - 0.3F ) * 3, 0.0F ) : 0.0F;
            drawPicture( painter, crownPicture, x, y - 56 - 50 * ( 1 - fall * fall ) - bounce, 2, gold, red, getFade( t, 0.8F ) );
            if ( t > 0.3F ) {
                Spray info{ 18, 44, 24, 50, yellow, 0xFF70C0, 2 };
                drawSpray( painter, x, floorY, info, seed, getPart( t, 0.3F, 1 ) );
            }
            break;
        }
        case PowerLook::EGG: {
            if ( isGround ) {
                break;
            }
            const float jump = 30 * std::fabs( std::sin( std::min( t * 1.6F, 1.0F ) * pi * 2 ) ) * ( 1 - std::min( t * 1.6F, 1.0F ) );
            const float shake = t > 0.6F ? std::sin( t * 120 ) * 2 : 0.0F;
            if ( t < 0.8F ) {
                drawPicture( painter, eggPicture, x + shake, floorY - 14 - jump, 2.2F * popOut( t / 0.2F ), gold, darkGold, 1 );
            }
            else {
                Spray info{ 30, 60, 40, 14, yellow, darkGold, 3 };
                drawSpray( painter, x, floorY, info, seed, getPart( t, 0.8F, 1 ) );
            }
            break;
        }
        case PowerLook::ELEMENTS: {
            if ( isGround ) {
                break;
            }
            constexpr std::array<uint32_t, 4> colors{ 0xFF6020, 0x90E8FF, 0x70E040, 0xD0D8FF };
            for ( size_t i = 0; i < colors.size(); ++i ) {
                for ( int32_t k = 5; k >= 0; --k ) {
                    const float part = std::max( t - static_cast<float>( k ) * 0.03F, 0.0F );
                    const float ray = pi / 2 * static_cast<float>( i ) + part * 11;
                    const float radius = 30 * std::sin( std::min( part + 0.1F, 1.0F ) * pi );
                    const float distance = 60 * part * part;
                    drawDot( painter, x + std::cos( ray ) * radius + effect.directionX * distance,
                             bodyY + 6 + std::sin( ray ) * radius * 0.7F + effect.directionY * distance, std::max( 6 - k, 1 ), k == 0 ? white : colors[i],
                             getFade( t, 0.6F ) * ( 1 - static_cast<float>( k ) * 0.14F ) );
                }
            }
            break;
        }
        case PowerLook::ANKH: {
            if ( isGround ) {
                for ( const float delay : { 0.0F, 0.12F, 0.24F } ) {
                    const float part = getPart( t, delay, delay + 0.6F );
                    groundRing( 260 * easeOut( part ), gold, part > 0 ? 1 - part : 0.0F, 4 );
                }
                break;
            }
            drawPillar( painter, x, floorY, 40 * std::sin( std::min( t * 1.3F, 1.0F ) * pi * 0.85F + 0.15F ), gold, 0.75F * getFade( t, 0.55F ) );
            drawPicture( painter, ankhPicture, x, y - 62 - 26 * easeOut( t ), 3.4F * popOut( t / 0.15F ), gold, darkGold, getFade( t, 0.65F ) );
            spray( { 40, 90, 90, 10, white, gold, 3 } );
            break;
        }
        case PowerLook::SPARKLE:
        default:
            if ( isGround ) {
                groundRing( 12 + 30 * easeOut( t ), gold, 1 - t );
            }
            else {
                spray( { 16, 36, 36, 16, white, gold, 2 } );
            }
            break;
        }
    }
}
