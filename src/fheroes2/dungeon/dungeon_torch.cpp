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

#include "dungeon_torch.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace
{
    constexpr double pi{ 3.14159265358979 };

    constexpr uint32_t makeRgb( const uint32_t red, const uint32_t green, const uint32_t blue )
    {
        return ( red << 16U ) | ( green << 8U ) | blue;
    }

    // The power is 0 .. 256.
    uint32_t blend( const uint32_t from, const uint32_t to, const uint32_t power )
    {
        const auto mix = [from, to, power]( const uint32_t shift ) {
            return ( ( ( ( from >> shift ) & 255U ) * ( 256U - power ) + ( ( to >> shift ) & 255U ) * power ) >> 8U ) << shift;
        };
        return mix( 16U ) | mix( 8U ) | mix( 0U );
    }
}

namespace Dungeon
{
    float getTorchHeat( const float x, const float y, const float height, const float time, const float phase )
    {
        const float part = y / height;
        if ( part < 0 || part >= 1 ) {
            return 0;
        }

        // The wave runs up and becomes stronger.
        const float bend
            = ( std::sin( time * 0.0105F - part * 4.6F + phase ) * 0.20F + std::sin( time * 0.0237F - part * 7.4F + phase * 2.3F ) * 0.10F ) * height * part * part;
        const float shape = part < 0.24F ? 0.55F + 0.45F * std::sqrt( part / 0.24F ) : std::pow( 1 - ( part - 0.24F ) / 0.76F, 0.85F );
        const float pulse = 1.0F + 0.16F * std::sin( time * 0.0301F - part * 9.0F + phase * 1.7F );
        const float halfWidth = height * 0.27F * shape * pulse;
        const float distance = std::fabs( x - bend ) / std::max( halfWidth, 0.1F );
        if ( distance >= 1 ) {
            return 0;
        }
        // The hottest part is close to the bottom.
        return std::clamp( ( 1 - distance * distance ) * ( 1.12F - part * 0.72F ) + 0.10F, 0.0F, 1.0F );
    }

    uint32_t getTorchColor( const float heat )
    {
        if ( heat > 0.90F ) {
            return makeRgb( 255, 250, 214 );
        }
        if ( heat > 0.66F ) {
            return makeRgb( 255, 220, 104 );
        }
        if ( heat > 0.40F ) {
            return makeRgb( 252, 160, 36 );
        }
        if ( heat > 0.22F ) {
            return makeRgb( 226, 88, 14 );
        }
        return makeRgb( 150, 34, 10 );
    }

    void drawTorchPicture( const TorchPicture & torch, const BlockPainter & drawBlock )
    {
        // A thick bundle of burning rags on a short stick. The head is much wider than the stick, and nothing shines like metal, otherwise it looks like a sword.
        static const std::array<const char *, 17> shape{ "...KEKEKE....", "..KEOEOEOEK..", ".KOEOFOFOEOK.", ".KRROEOEORrK.", ".KRrRRrRRrrK.", ".KrRRrRRrRrK.", ".KRRrRRrRrrK.",
                                                         "..KrRRrRRrK..", "...KVVVvvK...", "....KWWwK....", "....KWwwK....", "....KWWwK....", "....KWWwK....", "....KWwwK....",
                                                         ".....KWwK....", ".....KWwK....", "......KK....." };
        constexpr int32_t shapeWidth{ 13 };
        constexpr int32_t shapeHeight{ static_cast<int32_t>( shape.size() ) };

        const float now = torch.time;
        const bool isBurning = torch.isBurning;
        const float lean = torch.lean;
        const double topX = torch.x;
        const double topY = torch.y;

        // Sparks turn around the torch, a half of them is behind it.
        const auto drawOrbit = [&drawBlock, now, topX, topY, lean]( const bool isFront ) {
            constexpr int32_t count{ 4 };
            for ( int32_t i = 0; i < count; ++i ) {
                for ( int32_t tail = 3; tail >= 0; --tail ) {
                    const float angle = now * 0.0034F + static_cast<float>( i ) * static_cast<float>( pi ) * 2 / count - static_cast<float>( tail ) * 0.20F;
                    if ( ( std::sin( angle ) > 0 ) != isFront ) {
                        continue;
                    }
                    const float wave = 2.5F * std::sin( now * 0.0023F + static_cast<float>( i ) * 1.9F );
                    const double x = topX - static_cast<double>( lean * 7 ) + static_cast<double>( std::cos( angle ) * 13.5F );
                    const double y = topY + 7 + static_cast<double>( std::sin( angle ) * 5.0F + wave );
                    const int32_t size = tail < 2 ? 2 : 1;
                    const uint32_t color = i % 2 == 0 ? makeRgb( 206, 146, 255 ) : makeRgb( 255, 222, 120 );
                    drawBlock( x - size * 0.5, y - size * 0.5, size, size, tail == 0 ? blend( color, makeRgb( 255, 255, 255 ), 110 ) : color,
                               static_cast<uint32_t>( 240 - tail * 62 ) );
                }
            }
        };
        if ( isBurning ) {
            drawOrbit( false );

            const float flameHeight = torch.flameHeight;
            const float bend = torch.bend;
            const int32_t half = static_cast<int32_t>( flameHeight * 0.6F ) + 3;
            // Tongues at both sides grow and fall in turn. One narrow flame would look like a blade.
            const float leftHeight = flameHeight * ( 0.62F + 0.20F * std::sin( now * 0.0083F ) );
            const float rightHeight = flameHeight * ( 0.56F + 0.20F * std::sin( now * 0.0071F + 2.4F ) );
            for ( int32_t j = 0; j < static_cast<int32_t>( flameHeight ); ++j ) {
                const float way = static_cast<float>( j ) / flameHeight;
                const double shiftX = static_cast<double>( bend * way * std::sqrt( way ) * flameHeight );
                for ( int32_t i = -half; i <= half; ++i ) {
                    const float x = static_cast<float>( i );
                    const float y = static_cast<float>( j ) + 0.5F;
                    const float heat = std::max( { getTorchHeat( x * 0.70F, y, flameHeight, now, 1.3F ), getTorchHeat( x + 4.5F, y, leftHeight, now, 3.1F ) * 0.84F,
                                                   getTorchHeat( x - 4.5F, y, rightHeight, now, 5.2F ) * 0.84F } );
                    if ( heat > 0.12F ) {
                        // The edge of the flame is violet at the bottom only, because the magic comes from the torch.
                        const uint32_t color
                            = heat > 0.24F ? getTorchColor( heat ) : ( way < 0.30F ? makeRgb( 170, 60, 190 ) : makeRgb( 200, 58, 20 ) );
                        drawBlock( topX + shiftX + i, topY + 3 - j, 1, 1, color, 256 );
                    }
                }
            }
        }

        const float pulse = 0.5F + 0.5F * std::sin( now * 0.0052F );
        const uint32_t bandPower = isBurning ? static_cast<uint32_t>( 30 + 130 * pulse ) : 0U;
        for ( int32_t row = 0; row < shapeHeight; ++row ) {
            const double shiftX = static_cast<double>( -lean * static_cast<float>( row ) );
            for ( int32_t column = 0; column < shapeWidth; ++column ) {
                // Every spark in the rags lives its own life.
                const float glow = isBurning ? 0.5F + 0.5F * std::sin( now * 0.0067F + static_cast<float>( row * 5 + column * 3 ) ) : 0.0F;
                uint32_t color = 0;
                switch ( shape[static_cast<size_t>( row )][column] ) {
                case 'K':
                    color = makeRgb( 24, 12, 12 );
                    break;
                case 'E':
                    // Burnt cloth.
                    color = blend( makeRgb( 58, 28, 22 ), makeRgb( 236, 84, 20 ), static_cast<uint32_t>( glow * 200 ) );
                    break;
                case 'O':
                    color = isBurning ? blend( makeRgb( 240, 110, 24 ), makeRgb( 255, 214, 96 ), static_cast<uint32_t>( glow * 256 ) ) : makeRgb( 74, 40, 30 );
                    break;
                case 'F':
                    color = isBurning ? makeRgb( 255, 240, 170 ) : makeRgb( 90, 52, 38 );
                    break;
                case 'R':
                    color = makeRgb( 196, 158, 104 );
                    break;
                case 'r':
                    color = makeRgb( 134, 94, 56 );
                    break;
                case 'V':
                    color = blend( makeRgb( 150, 82, 210 ), makeRgb( 236, 190, 255 ), bandPower );
                    break;
                case 'v':
                    color = blend( makeRgb( 88, 38, 140 ), makeRgb( 180, 110, 240 ), bandPower );
                    break;
                case 'W':
                    color = makeRgb( 150, 92, 50 );
                    break;
                case 'w':
                    color = makeRgb( 96, 54, 32 );
                    break;
                default:
                    continue;
                }
                drawBlock( topX + shiftX + column - shapeWidth / 2, topY + row, 1, 1, color, 256 );
            }
        }
        if ( isBurning ) {
            drawOrbit( true );
        }
    }
}
