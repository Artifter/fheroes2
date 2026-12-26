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

#include "dungeon_hud_art.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "dungeon_torch.h"

namespace
{
    constexpr uint32_t colorOutline{ 0x180C0E };

    // The power is 0 .. 256.
    uint32_t mix( const uint32_t from, const uint32_t to, const uint32_t power )
    {
        const auto mixPart = [from, to, power]( const uint32_t shift ) {
            return ( ( ( ( from >> shift ) & 255U ) * ( 256U - power ) + ( ( to >> shift ) & 255U ) * power ) >> 8U ) << shift;
        };
        return mixPart( 16U ) | mixPart( 8U ) | mixPart( 0U );
    }

    uint32_t toPower( const double value )
    {
        return static_cast<uint32_t>( std::clamp( value, 0.0, 1.0 ) * 256 );
    }

    struct Metal
    {
        uint32_t light;
        uint32_t middle;
        uint32_t dark;
        uint32_t gem;
        uint32_t gemLight;
    };

    Metal getMetal( const Dungeon::HudArt::FrameStyle style, const double time )
    {
        switch ( style ) {
        case Dungeon::HudArt::FrameStyle::IRON:
            return { 0x7C7684, 0x565060, 0x342F3C, 0x3C3446, 0x5C5468 };
        case Dungeon::HudArt::FrameStyle::MAGIC: {
            const uint32_t pulse = toPower( 0.5 + 0.5 * std::sin( time * 0.0052 ) );
            return { 0xFFE49A, 0xE8B048, 0x92602A, mix( 0xA050E0, 0xE8B8FF, pulse ), 0xFFF0FF };
        }
        default:
            return { 0xE2B45E, 0xB4803A, 0x6C4622, 0x7A3AB4, 0xC890F0 };
        }
    }
}

namespace Dungeon
{
    HudArt::HudArt( Frame & frame, const int32_t scale, const int32_t size, const double time )
        : _frame( frame )
        , _scale( scale )
        , _size( size )
        , _time( std::fmod( time, 4096000.0 ) )
    {
        // Do nothing.
    }

    void HudArt::drawBlock( const double x, const double y, const int32_t width, const int32_t height, const uint32_t color, const uint32_t alpha )
    {
        const int32_t left = static_cast<int32_t>( std::lround( x * _scale ) );
        const int32_t top = static_cast<int32_t>( std::lround( y * _scale ) );
        const int32_t fromX = std::max( left, 0 );
        const int32_t fromY = std::max( top, 0 );
        const int32_t toX = std::min( left + width * _scale, _frame.width );
        const int32_t toY = std::min( top + height * _scale, _frame.height );

        for ( int32_t row = fromY; row < toY; ++row ) {
            uint32_t * line = _frame.pixels.data() + static_cast<ptrdiff_t>( row ) * _frame.width;
            for ( int32_t column = fromX; column < toX; ++column ) {
                line[column] = 0xFF000000U | ( alpha >= 256 ? color : mix( line[column], color, alpha ) );
            }
        }
    }

    void HudArt::_drawArt( const int32_t x, const int32_t y, const int32_t column, const int32_t row, const uint32_t color, const uint32_t alpha /* = 256 */ )
    {
        drawBlock( x + column * _size, y + row * _size, _size, _size, color, alpha );
    }

    fheroes2::Size HudArt::drawHearts( const int32_t x, const int32_t y, const Health & health )
    {
        static constexpr std::array<const char *, 13> shape{ "..KKKK...KKKK..", ".KDRRRK.KRRRDK.", "KDRWWRRKRRRRRDK", "KRWWRRRRRRRRRdK", "KRWRRRRRRRRRRdK",
                                                             "KRRRRRRRRRRRddK", "KDRRRRRRRRRRddK", ".KDRRRRRRRRddK.", "..KDRRRRRRddK..", "...KDRRRRddK...",
                                                             "....KDRRddK....", ".....KDddK.....", "......KKK......" };
        constexpr int32_t stepX{ 14 };
        constexpr int32_t stepY{ 12 };

        // Red, blue for the shield and empty.
        struct Paint
        {
            uint32_t light;
            uint32_t bright;
            uint32_t middle;
            uint32_t dark;
        };
        static constexpr Paint blood{ 0xFFC4B4, 0xF4584A, 0xD8242C, 0x8E1026 };
        static constexpr Paint shield{ 0xE6F4FF, 0x86B8FF, 0x4C80E6, 0x263C98 };
        static constexpr Paint empty{ 0x5C2A38, 0x42202C, 0x34161F, 0x240E16 };

        const int32_t bloodHearts = ( std::max( health.maxHp, 1 ) + 1 ) / 2;
        const int32_t shieldHearts = ( std::max( health.shield, 0 ) + 1 ) / 2;
        const int32_t count = bloodHearts + shieldHearts;

        const bool isLow = health.hp * 4 <= health.maxHp || health.hp <= 2;
        const int32_t lastFull = std::max( ( health.hp + 1 ) / 2 - 1, 0 );

        for ( int32_t i = 0; i < count; ++i ) {
            const bool isShield = i >= bloodHearts;
            const int32_t first = isShield ? ( i - bloodHearts ) * 2 : i * 2;
            const int32_t value = isShield ? health.shield : health.hp;
            const int32_t limit = isShield ? health.shield : health.maxHp;

            int32_t placeY = y + i / heartsInRow * stepY * _size;
            // The last heart beats when it becomes dangerous.
            const double beat = std::fmod( _time, 700.0 );
            if ( !isShield && isLow && i == lastFull && ( beat < 90 || ( beat > 190 && beat < 280 ) ) ) {
                placeY -= _size;
            }
            if ( health.isHurt && !isShield ) {
                placeY += ( static_cast<int32_t>( _time / 40 ) + i ) % 2 == 0 ? _size : 0;
            }
            const int32_t placeX = x + i % heartsInRow * stepX * _size;

            for ( int32_t row = 0; row < static_cast<int32_t>( shape.size() ); ++row ) {
                for ( int32_t column = 0; column < 15; ++column ) {
                    const char pixel = shape[static_cast<size_t>( row )][column];
                    if ( pixel == '.' ) {
                        continue;
                    }
                    if ( pixel == 'K' ) {
                        _drawArt( placeX, placeY, column, row, colorOutline );
                        continue;
                    }

                    const int32_t point = first + ( column < 7 ? 0 : 1 );
                    if ( point >= limit ) {
                        // There is only a half of the heart.
                        _drawArt( placeX, placeY, column, row, colorOutline, 200 );
                        continue;
                    }

                    const bool isFull = point < value;
                    const bool isLost = !isShield && !isFull && point + 0.4 < health.shownHp;
                    const Paint & paint = isFull ? ( isShield ? shield : blood ) : empty;
                    uint32_t color = pixel == 'W' ? paint.light : ( pixel == 'D' ? paint.bright : ( pixel == 'd' ? paint.dark : paint.middle ) );
                    // The upper part is lighter.
                    if ( pixel == 'R' && row < 4 ) {
                        color = mix( color, paint.bright, 110 );
                    }
                    if ( isLost ) {
                        color = 0xFFF2D8;
                    }
                    _drawArt( placeX, placeY, column, row, color );
                }
            }
        }

        const int32_t columns = std::min( count, heartsInRow );
        const int32_t rows = ( count + heartsInRow - 1 ) / heartsInRow;
        return { ( columns * stepX + 1 ) * _size, ( rows * stepY + 1 ) * _size };
    }

    void HudArt::drawGauge( const fheroes2::Rect & area, const GaugeType type, const double value, const double shownValue, const bool isBlinking )
    {
        const int32_t columns = area.width / _size;
        const int32_t rows = area.height / _size;
        const Metal metal = getMetal( FrameStyle::GOLD, _time );

        // The tube.
        for ( int32_t column = 0; column < columns; ++column ) {
            const bool isEnd = column == 0 || column == columns - 1;
            for ( int32_t row = 0; row < rows; ++row ) {
                const bool isBorder = row == 0 || row == rows - 1;
                if ( isEnd && isBorder ) {
                    continue;
                }
                uint32_t color = 0x1E0E14;
                if ( isEnd || isBorder ) {
                    color = colorOutline;
                }
                else if ( row == 1 ) {
                    color = metal.middle;
                }
                else if ( row == rows - 2 ) {
                    color = metal.dark;
                }
                else if ( column == 1 || column == columns - 2 ) {
                    color = metal.middle;
                }
                else if ( row == 2 ) {
                    color = 0x0E0608;
                }
                _drawArt( area.x, area.y, column, row, color );
            }
        }

        const int32_t inside = columns - 4;
        const int32_t depth = rows - 4;
        const int32_t length = value <= 0 ? 0 : std::max( static_cast<int32_t>( std::lround( std::min( value, 1.0 ) * inside ) ), 1 );
        const int32_t shownLength = static_cast<int32_t>( std::lround( std::clamp( shownValue, 0.0, 1.0 ) * inside ) );
        const double seconds = _time / 1000;
        const bool isFire = type == GaugeType::FIRE;

        const std::array<uint32_t, 4> hot
            = isFire ? std::array<uint32_t, 4>{ 0xFFF2B0, 0xFFB83C, 0xE8641A, 0x8E2410 } : std::array<uint32_t, 4>{ 0xFFA890, 0xF04838, 0xC01C28, 0x740C20 };

        for ( int32_t column = 0; column < std::max( length, shownLength ); ++column ) {
            for ( int32_t row = 0; row < depth; ++row ) {
                if ( column >= length ) {
                    // It was lost a moment ago.
                    _drawArt( area.x, area.y, column + 2, row + 2, 0xFFF2D8, 200 );
                    continue;
                }

                // Every row has its own color, and light waves run to the front.
                const double part = ( row + 0.5 ) / depth;
                double heat = 0.98 - part * 0.86;
                const double wave = std::sin( column * 0.16 - seconds * 4.2 + row * 0.5 ) * std::sin( column * 0.053 - seconds * 1.3 );
                heat += std::max( wave - 0.35, 0.0 ) * 0.42;
                // The front is the hottest.
                const int32_t distance = length - 1 - column;
                heat += distance < 8 ? ( 8 - distance ) * 0.055 : 0.0;
                if ( isBlinking ) {
                    heat *= 0.66;
                }

                const double level = std::clamp( ( 1 - heat ) * 3, 0.0, 2.999 );
                const size_t index = static_cast<size_t>( level );
                // Only few steps between two colors, so it is still pixel art.
                const uint32_t step = static_cast<uint32_t>( ( level - static_cast<double>( index ) ) * 3 ) * 85U;
                _drawArt( area.x, area.y, column + 2, row + 2, mix( hot[index], hot[index + 1], step ) );
            }
        }

        // Glass and marks of quarters.
        for ( int32_t i = 1; i < 4; ++i ) {
            const int32_t column = 2 + inside * i / 4;
            _drawArt( area.x, area.y, column, 2, metal.dark, 220 );
            _drawArt( area.x, area.y, column, rows - 3, metal.dark, 220 );
        }
        for ( int32_t column = 3; column < columns - 3; ++column ) {
            _drawArt( area.x, area.y, column, 2, 0xFFFFFF, column < length + 2 ? 70U : 26U );
        }

        if ( isFire && length > 0 ) {
            // Small tongues above the end of the fire.
            for ( int32_t i = -3; i <= 2; ++i ) {
                const double height = ( 3 - std::fabs( i + 0.5 ) ) * ( 1.0 + 0.6 * std::sin( _time * 0.013 + i * 1.7 ) );
                const int32_t column = std::clamp( length + 1 + i, 2, columns - 3 );
                for ( int32_t j = 0; j < static_cast<int32_t>( height ); ++j ) {
                    _drawArt( area.x, area.y, column, 1 - j, j == 0 ? 0xFFDC68 : 0xE2580E );
                }
            }
        }

        // Gems at both ends.
        for ( const int32_t center : { 0, columns - 1 } ) {
            for ( int32_t row = -3; row <= 3; ++row ) {
                for ( int32_t column = -3; column <= 3; ++column ) {
                    const int32_t distance = std::abs( row ) + std::abs( column );
                    if ( distance > 3 ) {
                        continue;
                    }
                    const uint32_t color = distance == 3 ? colorOutline : ( distance == 2 ? ( row < 0 ? metal.light : metal.dark ) : ( row < 0 || column < 0 ? metal.gemLight : metal.gem ) );
                    _drawArt( area.x, area.y, center + column, rows / 2 + row, color );
                }
            }
        }
    }

    void HudArt::drawTorch( const int32_t x, const int32_t y, const double fuel )
    {
        TorchPicture torch;
        torch.time = static_cast<float>( _time );
        torch.isBurning = fuel > 0;
        torch.lean = 0.10F + 0.07F * std::sin( torch.time * 0.0021F );
        torch.bend = 0.10F * std::sin( torch.time * 0.0017F );
        torch.flameHeight = ( 11 + 12 * static_cast<float>( std::clamp( fuel, 0.0, 1.0 ) ) ) * ( 1 + 0.06F * std::sin( torch.time * 0.021F ) );
        torch.x = static_cast<double>( torch.lean ) * 8;
        torch.y = -17;

        // A soft light behind it.
        if ( torch.isBurning ) {
            constexpr int32_t radius{ 22 };
            const double power = ( 0.35 + 0.45 * fuel ) * ( 1 + 0.08 * std::sin( _time * 0.019 ) );
            for ( int32_t row = -radius; row <= radius; ++row ) {
                for ( int32_t column = -radius; column <= radius; ++column ) {
                    const double distance = std::hypot( row, column ) / radius;
                    if ( distance < 1 ) {
                        _drawArt( x, y, column, row - 22, 0xFF8C28, toPower( ( 1 - distance ) * ( 1 - distance ) * power * 0.6 ) );
                    }
                }
            }
        }

        drawTorchPicture( torch, [this, x, y]( const double artX, const double artY, const int32_t width, const int32_t height, const uint32_t color, const uint32_t alpha ) {
            drawBlock( x + std::floor( artX ) * _size, y + std::floor( artY ) * _size, width * _size, height * _size, color, alpha );
        } );
    }

    void HudArt::drawCoin( const int32_t x, const int32_t y, const bool isShining )
    {
        static constexpr std::array<const char *, 11> shape{ "...KKKKK...", ".KKLLLLMKK.", ".KLLMMMMDK.", "KLLMLLDMMDK", "KLMLMMMDMDK", "KLMLMMMDMDK",
                                                             "KLMLMMMDMDK", "KMMMDDDMDDK", ".KMMMMMDDK.", ".KKMDDDDKK.", "...KKKKK..." };
        // A shine runs over it from time to time.
        const int32_t shine = static_cast<int32_t>( std::fmod( _time, 3200.0 ) / 32 );
        for ( int32_t row = 0; row < static_cast<int32_t>( shape.size() ); ++row ) {
            for ( int32_t column = 0; column < 11; ++column ) {
                const char pixel = shape[static_cast<size_t>( row )][column];
                if ( pixel == '.' ) {
                    continue;
                }
                uint32_t color = pixel == 'K' ? 0x2A1408 : ( pixel == 'L' ? 0xFFE890 : ( pixel == 'M' ? 0xF0B838 : 0xA86818 ) );
                if ( pixel != 'K' && ( isShining || std::abs( row + column - shine ) <= 1 ) ) {
                    color = mix( color, 0xFFFFFF, 170 );
                }
                _drawArt( x, y, column, row, color );
            }
        }
    }

    void HudArt::drawKey( const int32_t x, const int32_t y, const bool isShining )
    {
        static constexpr std::array<const char *, 9> shape{ "..KKKK..........", ".KLLLMK.........", "KLLKKMMKKKKKKKK.", "KLK..KLLLLLLLLMK", "KMK..KMMMMDMDMDK",
                                                            "KMMKKMDKKKKDKDK.", ".KMMMDK..KDKDK..", "..KKKK....K.K...", "................" };
        for ( int32_t row = 0; row < static_cast<int32_t>( shape.size() ); ++row ) {
            for ( int32_t column = 0; column < 16; ++column ) {
                const char pixel = shape[static_cast<size_t>( row )][column];
                if ( pixel == '.' ) {
                    continue;
                }
                uint32_t color = pixel == 'K' ? 0x2A1408 : ( pixel == 'L' ? 0xFFE890 : ( pixel == 'M' ? 0xE8AC38 : 0xA86818 ) );
                if ( pixel != 'K' && isShining ) {
                    color = mix( color, 0xFFFFFF, 170 );
                }
                _drawArt( x, y, column, row, color );
            }
        }
    }

    void HudArt::drawFrame( const fheroes2::Rect & area, const FrameStyle style, const uint32_t glassAlpha )
    {
        const Metal metal = getMetal( style, _time );
        const int32_t width = area.width / _size;
        const int32_t height = area.height / _size;

        drawBlock( area.x + 2 * _size, area.y + 2 * _size, ( width - 4 ) * _size, ( height - 4 ) * _size, 0x120C16, glassAlpha );

        const auto drawLine = [this, &area]( const int32_t column, const int32_t row, const int32_t columns, const int32_t rows, const uint32_t color ) {
            drawBlock( area.x + column * _size, area.y + row * _size, columns * _size, rows * _size, color, 256 );
        };
        drawLine( 1, 0, width - 2, 1, colorOutline );
        drawLine( 1, height - 1, width - 2, 1, colorOutline );
        drawLine( 0, 1, 1, height - 2, colorOutline );
        drawLine( width - 1, 1, 1, height - 2, colorOutline );
        drawLine( 1, 1, width - 2, 1, metal.light );
        drawLine( 1, 1, 1, height - 2, metal.middle );
        drawLine( width - 2, 1, 1, height - 2, metal.middle );
        drawLine( 1, height - 2, width - 2, 1, metal.dark );
        drawLine( 2, 2, width - 4, 1, colorOutline );
        drawLine( 2, 2, 1, height - 4, colorOutline );
        drawLine( width - 3, 2, 1, height - 4, colorOutline );
        drawLine( 2, height - 3, width - 4, 1, colorOutline );

        // Gems at corners.
        for ( const int32_t centerY : { 1, height - 2 } ) {
            for ( const int32_t centerX : { 1, width - 2 } ) {
                for ( int32_t row = -2; row <= 2; ++row ) {
                    for ( int32_t column = -2; column <= 2; ++column ) {
                        const int32_t distance = std::abs( row ) + std::abs( column );
                        if ( distance > 2 ) {
                            continue;
                        }
                        const uint32_t color
                            = distance == 2 ? colorOutline : ( distance == 1 ? ( row < 0 || column < 0 ? metal.light : metal.dark ) : metal.gemLight );
                        _drawArt( area.x, area.y, centerX + column, centerY + row, color );
                    }
                }
            }
        }
    }

    void HudArt::drawSlot( const fheroes2::Rect & area, const FrameStyle style, const double charge )
    {
        const int32_t width = area.width / _size;
        const int32_t height = area.height / _size;

        // A glow around the slot which is ready.
        if ( style == FrameStyle::MAGIC ) {
            const double pulse = 0.55 + 0.45 * std::sin( _time * 0.0052 );
            for ( int32_t i = 1; i <= 5; ++i ) {
                const uint32_t alpha = toPower( ( 0.34 - i * 0.058 ) * pulse );
                drawBlock( area.x - i * _size, area.y - i * _size, ( width + 2 * i ) * _size, _size, 0xB060FF, alpha );
                drawBlock( area.x - i * _size, area.y + ( height + i - 1 ) * _size, ( width + 2 * i ) * _size, _size, 0xB060FF, alpha );
                drawBlock( area.x - i * _size, area.y - ( i - 1 ) * _size, _size, ( height + 2 * i - 2 ) * _size, 0xB060FF, alpha );
                drawBlock( area.x + ( width + i - 1 ) * _size, area.y - ( i - 1 ) * _size, _size, ( height + 2 * i - 2 ) * _size, 0xB060FF, alpha );
            }
        }

        // Dark velvet, lighter in the middle.
        for ( int32_t row = 2; row < height - 2; ++row ) {
            for ( int32_t column = 2; column < width - 2; ++column ) {
                const double distance = std::hypot( ( column - width * 0.5 ) / width, ( row - height * 0.5 ) / height ) * 1.6;
                const uint32_t color = style == FrameStyle::IRON ? mix( 0x2C2832, 0x141116, toPower( distance ) ) : mix( 0x46305E, 0x1A1024, toPower( distance ) );
                _drawArt( area.x, area.y, column, row, color );
            }
        }

        // The magic fills it from the bottom.
        if ( charge > 0 && charge < 1 ) {
            const int32_t inside = height - 6;
            const int32_t filled = static_cast<int32_t>( std::lround( charge * inside ) );
            for ( int32_t column = 3; column < width - 3; ++column ) {
                const double wave = 0.9 * std::sin( column * 0.45 + _time * 0.004 );
                const int32_t top = height - 3 - std::clamp( filled + static_cast<int32_t>( std::lround( wave ) ), 0, inside );
                for ( int32_t row = top; row < height - 3; ++row ) {
                    _drawArt( area.x, area.y, column, row, row == top ? 0xE0A8FF : mix( 0x9A4CE0, 0x4A1E84, static_cast<uint32_t>( std::min( ( row - top ) * 14, 256 ) ) ), 210 );
                }
            }
        }

        drawFrame( area, style, 0 );
    }

    void HudArt::drawKeyCap( const fheroes2::Rect & area )
    {
        const int32_t width = area.width / _size;
        const int32_t height = area.height / _size;
        for ( int32_t row = 0; row < height; ++row ) {
            for ( int32_t column = 0; column < width; ++column ) {
                const bool isSide = column == 0 || column == width - 1;
                const bool isEdge = row == 0 || row == height - 1;
                if ( isSide && isEdge ) {
                    continue;
                }
                uint32_t color = 0x4A3E58;
                if ( isSide || isEdge ) {
                    color = colorOutline;
                }
                else if ( row == 1 ) {
                    color = 0x8A78A0;
                }
                else if ( row >= height - 3 ) {
                    color = 0x2A2036;
                }
                _drawArt( area.x, area.y, column, row, color );
            }
        }
    }
}
