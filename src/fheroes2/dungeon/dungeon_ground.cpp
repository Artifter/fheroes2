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

#include "dungeon_ground.h"

#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <mutex>
#include <system_error>
#include <thread>

namespace Dungeon
{
    namespace
    {
        constexpr int32_t tileSize{ 48 };
        constexpr int32_t wallLift{ 14 };
        constexpr int32_t wallFaceTop{ 10 };
        constexpr int32_t wallFaceHeight{ tileSize - wallFaceTop };

        // The size of the repeated pattern.
        constexpr int32_t patternTiles{ 8 };
        constexpr int32_t patternSize{ patternTiles * tileSize };

        constexpr float tileLength{ static_cast<float>( tileSize ) };
        constexpr float faceLength{ static_cast<float>( wallFaceHeight ) };

        bool isWallType( const TileType type )
        {
            return type == TileType::WALL || type == TileType::CRACKED_WALL || type == TileType::NOTHING;
        }

        // A smooth step from 0 to 1.
        float rise( const float from, const float to, const float value )
        {
            const float part = std::clamp( ( value - from ) / ( to - from ), 0.0F, 1.0F );
            return part * part * ( 3 - 2 * part );
        }

        int32_t wrap( const int32_t value, const int32_t period )
        {
            return ( ( value % period ) + period ) % period;
        }

        // The size of a cell must be a divisor of the size of the pattern.
        float getNoiseAt( const float x, const float y, const float cell, const int32_t seed )
        {
            return getSmoothNoise( x / cell, y / cell, static_cast<int32_t>( static_cast<float>( patternSize ) / cell + 0.5F ), seed );
        }

        // Several layers of noise, every next one is twice smaller.
        float getClouds( const float x, const float y, const float cell, const int32_t seed, const int32_t layers )
        {
            float sum = 0;
            float total = 0;
            float power = 1;
            float size = cell;
            for ( int32_t i = 0; i < layers; ++i ) {
                sum += getNoiseAt( x, y, size, seed + i * 17 ) * power;
                total += power;
                power *= 0.55F;
                size *= 0.5F;
            }
            return sum / total;
        }

        // A thin line where the noise is equal to 0.5: 1 is the middle of the line.
        float getLine( const float noise, const float width )
        {
            return std::max( 1 - std::fabs( noise - 0.5F ) / width, 0.0F );
        }

        // One point of the surface before the light.
        struct Point
        {
            // In pixels of the art.
            float height{ 0 };
            Rgb color;
            // 0 - dry stone, 1 - a mirror.
            float gloss{ 0 };
            // The light of the point itself.
            float glow{ 0 };
        };

        struct CellInfo
        {
            // The distance to the border with the nearest neighbour.
            float edge{ 0 };
            // The distance to the center.
            float center{ 0 };
            float dx{ 0 };
            float dy{ 0 };
            int32_t id{ 0 };
        };

        // Every point belongs to the nearest center. Centers are in a grid but they are moved randomly. If rows are shifted, it looks like honeycombs.
        CellInfo getCell( const float x, const float y, const float sizeX, const float sizeY, const float randomness, const bool isShifted, const int32_t seed )
        {
            const int32_t columns = static_cast<int32_t>( static_cast<float>( patternSize ) / sizeX + 0.5F );
            const int32_t rows = static_cast<int32_t>( static_cast<float>( patternSize ) / sizeY + 0.5F );
            const int32_t row = static_cast<int32_t>( std::floor( y / sizeY ) );

            CellInfo best;
            float first = 1.0e9F;
            float second = 1.0e9F;
            float secondX = 0;
            float secondY = 0;

            for ( int32_t dy = -1; dy <= 1; ++dy ) {
                const int32_t cellRow = row + dy;
                const float shift = isShifted && ( cellRow & 1 ) != 0 ? 0.5F : 0.0F;
                const int32_t column = static_cast<int32_t>( std::floor( x / sizeX - shift ) );
                for ( int32_t dx = -1; dx <= 1; ++dx ) {
                    const int32_t id = wrap( cellRow, rows ) * columns + wrap( column + dx, columns );
                    const float centerX = ( static_cast<float>( column + dx ) + shift + 0.5F + ( getNoise( id, 1, seed ) - 0.5F ) * randomness ) * sizeX;
                    const float centerY = ( static_cast<float>( cellRow ) + 0.5F + ( getNoise( id, 2, seed ) - 0.5F ) * randomness ) * sizeY;
                    const float distanceX = x - centerX;
                    const float distanceY = y - centerY;
                    const float distance = distanceX * distanceX + distanceY * distanceY;
                    if ( distance < first ) {
                        second = first;
                        secondX = best.dx;
                        secondY = best.dy;
                        first = distance;
                        best.dx = distanceX;
                        best.dy = distanceY;
                        best.id = id;
                    }
                    else if ( distance < second ) {
                        second = distance;
                        secondX = distanceX;
                        secondY = distanceY;
                    }
                }
            }

            best.center = std::sqrt( first );
            const float between = std::max( std::hypot( secondX - best.dx, secondY - best.dy ), 0.1F );
            best.edge = ( second - first ) / ( 2 * between );
            return best;
        }

        // The distance to the border of a rectangle with round corners, it is positive inside.
        float getInside( const float x, const float y, const float left, const float top, const float right, const float bottom, const float round )
        {
            const float halfWidth = ( right - left ) / 2;
            const float halfHeight = ( bottom - top ) / 2;
            const float dx = std::fabs( x - left - halfWidth ) - halfWidth + round;
            const float dy = std::fabs( y - top - halfHeight ) - halfHeight + round;
            if ( dx > 0 && dy > 0 ) {
                return round - std::sqrt( dx * dx + dy * dy );
            }
            return round - std::max( dx, dy );
        }

        // Long cracks which go through several stones: 1 is the middle of the crack.
        float getCrack( const float x, const float y, const int32_t seed, const float amount )
        {
            const float mask = rise( 1 - amount, 1.12F - amount, getNoiseAt( x, y, 96, seed + 3 ) );
            if ( mask <= 0 ) {
                return 0;
            }
            const float bendX = ( getNoiseAt( x, y, 8, seed + 1 ) - 0.5F ) * 7;
            const float bendY = ( getNoiseAt( x, y, 8, seed + 2 ) - 0.5F ) * 7;
            const CellInfo cell = getCell( x + bendX, y + bendY, 64, 64, 0.9F, false, seed );
            return std::max( 1 - cell.edge / 0.75F, 0.0F ) * mask;
        }

        // ------------------------------------------------------------ Floors

        // Big worn slabs, moss between them and wet spots.
        Point getFlagstone( const GroundLook & look, const float x, const float y )
        {
            const float px = x + ( getNoiseAt( x, y, 6, 11 ) - 0.5F ) * 1.5F;
            const float py = y + ( getNoiseAt( x, y, 6, 12 ) - 0.5F ) * 1.5F;
            const int32_t tileX = static_cast<int32_t>( std::floor( px / tileLength ) );
            const int32_t tileY = static_cast<int32_t>( std::floor( py / tileLength ) );
            const float inX = px - static_cast<float>( tileX ) * tileLength;
            const float inY = py - static_cast<float>( tileY ) * tileLength;
            const uint32_t kind = getHash( wrap( tileX, patternTiles ), wrap( tileY, patternTiles ), 100 ) % 16;
            const bool isSplitX = kind >= 9 && ( kind < 11 || kind >= 13 || inY > tileLength / 2 );
            const bool isSplitY = ( kind >= 6 && kind < 9 ) || kind >= 11;
            const int32_t partX = isSplitX && inX > tileLength / 2 ? 1 : 0;
            const int32_t partY = isSplitY && inY > tileLength / 2 ? 1 : 0;
            const float width = isSplitX ? tileLength / 2 : tileLength;
            const float height = isSplitY ? tileLength / 2 : tileLength;
            const float left = static_cast<float>( partX ) * width;
            const float top = static_cast<float>( partY ) * height;
            const int32_t id = ( wrap( tileY, patternTiles ) * patternTiles + wrap( tileX, patternTiles ) ) * 4 + partY * 2 + partX;

            float inside = getInside( inX, inY, left, top, left + width, top + height, 4 ) - 0.9F;
            // Broken edges.
            inside -= rise( 0.58F, 0.95F, getNoiseAt( x, y, 12, 13 ) ) * 7;

            const float rough = getClouds( x, y, 12, 14, 4 );
            const float grain = getNoiseAt( x, y, 1.5F, 15 );
            const float moss = rise( 0.47F, 0.66F, getClouds( x, y, 48, 16, 3 ) );
            const float tufts = getNoiseAt( x, y, 2, 17 ) * 0.6F + getNoiseAt( x, y, 4, 18 ) * 0.4F;

            Point point;
            if ( inside <= 0 ) {
                point.height = -1.4F + rough * 0.8F + grain * 0.3F;
                point.color = look.floor.get( 0.08F + rough * 0.16F + grain * 0.05F );
                const float cover = std::clamp( moss * 1.6F + 0.25F, 0.0F, 1.0F );
                point.color = mix( point.color, look.floorSecond.get( 0.12F + tufts * 0.62F ), cover );
                point.height += cover * tufts * 2.2F;
                return point;
            }

            const float edge = rise( 0, 3.2F, inside );
            const float pit = rise( 0.70F, 0.88F, getNoiseAt( x, y, 3, 19 ) );
            const float crack = getCrack( x, y, 20, 0.46F );
            const float wet = rise( 0.52F, 0.70F, getClouds( x, y, 64, 25, 3 ) );

            point.height = edge * 2.1F + rough * 1.7F + grain * 0.30F - pit * 0.6F - crack * 1.6F
                           + ( inX - left ) * ( getNoise( id, 1, 26 ) - 0.5F ) * 0.035F + ( inY - top ) * ( getNoise( id, 2, 26 ) - 0.5F ) * 0.035F;
            const float tone = 0.40F + ( getNoise( id, 3, 26 ) - 0.5F ) * 0.18F + ( rough - 0.5F ) * 0.55F + ( grain - 0.5F ) * 0.10F - pit * 0.10F;
            point.color = look.floor.get( tone * ( 0.70F + 0.30F * edge ) * ( 1 - crack * 0.6F ) );
            // Every stone has a bit different color.
            const float hue = getNoise( id, 4, 26 ) - 0.5F;
            point.color = { point.color.r * ( 1 + hue * 0.12F ), point.color.g, point.color.b * ( 1 - hue * 0.14F ) };
            point.color = point.color * ( 1 - wet * 0.28F );
            point.gloss = 0.16F + wet * 0.62F * ( 1 - pit );

            const float cover = moss * rise( 0.30F, 0.75F, tufts + ( 1 - edge ) * 0.55F + moss * 0.18F - 0.12F );
            point.color = mix( point.color, look.floorSecond.get( 0.16F + tufts * 0.66F ), cover );
            point.height += cover * tufts * 1.5F;
            point.gloss *= 1 - cover;
            return point;
        }

        // Small bricks under shallow water.
        Point getHerringbone( const GroundLook & look, const float x, const float y )
        {
            constexpr float size{ 12 };
            const float px = x + ( getNoiseAt( x, y, 6, 31 ) - 0.5F ) * 1.3F;
            const float py = y + ( getNoiseAt( x, y, 6, 32 ) - 0.5F ) * 1.3F;
            const int32_t column = static_cast<int32_t>( std::floor( px / size ) );
            const int32_t row = static_cast<int32_t>( std::floor( py / size ) );
            const int32_t part = wrap( column - row, 4 );
            const bool isAside = part < 2;
            const int32_t brickX = part == 1 ? column - 1 : column;
            const int32_t brickY = part == 2 ? row - 1 : row;
            const float left = static_cast<float>( brickX ) * size;
            const float top = static_cast<float>( brickY ) * size;
            constexpr int32_t period{ patternSize / 12 };
            const int32_t id = wrap( brickY, period ) * period + wrap( brickX, period );

            float inside = getInside( px, py, left, top, left + ( isAside ? size * 2 : size ), top + ( isAside ? size : size * 2 ), 2 ) - 0.55F;
            inside -= rise( 0.62F, 0.95F, getNoiseAt( x, y, 6, 33 ) ) * 4;

            const float rough = getClouds( x, y, 8, 34, 3 );
            const float grain = getNoiseAt( x, y, 1.5F, 35 );
            const float algae = rise( 0.50F, 0.68F, getClouds( x, y, 48, 36, 3 ) );
            const float edge = rise( 0, 2.0F, inside );
            // Some bricks have sunk.
            const float sink = getNoise( id, 1, 37 ) * 1.5F;

            Point point;
            point.height = inside <= 0 ? -1.3F + rough * 0.7F : edge * 1.7F + rough * 1.2F + grain * 0.25F - sink * 0.6F;
            const float tone = inside <= 0 ? 0.06F + rough * 0.14F
                                           : ( 0.40F + ( getNoise( id, 2, 37 ) - 0.5F ) * 0.26F + ( rough - 0.5F ) * 0.40F + ( grain - 0.5F ) * 0.10F ) * ( 0.68F + 0.32F * edge );
            point.color = look.floor.get( tone );
            const float hue = getNoise( id, 3, 37 ) - 0.5F;
            point.color = { point.color.r * ( 1 + hue * 0.30F ), point.color.g, point.color.b * ( 1 - hue * 0.12F ) };
            point.color = mix( point.color, look.floorSecond.get( 0.20F + rough * 0.5F ), algae * ( inside <= 0 ? 0.85F : 0.45F * ( 0.4F + rough ) ) );
            point.gloss = 0.42F;

            // Puddles fill joints first.
            const float level = rise( 0.44F, 0.66F, getClouds( x, y, 96, 38, 3 ) ) * 4.6F - 1.5F;
            const float depth = level - point.height;
            if ( depth > 0 ) {
                const float water = std::min( depth * 0.9F, 1.0F );
                point.color = mix( point.color * ( 1 - 0.32F * water ), look.water.middle * 0.62F, 0.34F * water );
                point.height = level;
                point.gloss = 0.42F + 0.56F * water;
            }
            else if ( depth > -0.35F ) {
                // The wet border.
                point.color = point.color * 0.82F;
                point.gloss = 0.7F;
            }
            return point;
        }

        // Trodden earth, stones in it, roots and dry grass.
        Point getEarth( const GroundLook & look, const float x, const float y )
        {
            const float hills = getClouds( x, y, 48, 41, 4 );
            const float grain = getNoiseAt( x, y, 1.5F, 42 );
            const float crumbs = getNoiseAt( x, y, 3, 43 );

            Point point;
            point.height = hills * 5.0F + crumbs * 0.9F + grain * 0.5F;
            point.color = look.floor.get( 0.18F + hills * 0.42F + ( crumbs - 0.5F ) * 0.16F + ( grain - 0.5F ) * 0.14F );

            // Stones.
            const float bendX = x + ( getNoiseAt( x, y, 8, 44 ) - 0.5F ) * 3.0F;
            const float bendY = y + ( getNoiseAt( x, y, 8, 45 ) - 0.5F ) * 3.0F;
            for ( int32_t i = 0; i < 2; ++i ) {
                const float cellSize = i == 0 ? 24.0F : 8.0F;
                const CellInfo cell = getCell( bendX, bendY, cellSize, cellSize, 0.7F, false, 46 + i );
                const float chance = getNoise( cell.id, 5, 48 + i );
                if ( chance > ( i == 0 ? 0.40F : 0.34F ) ) {
                    continue;
                }
                const float radius = std::min( cellSize * ( 0.22F + 0.22F * getNoise( cell.id, 6, 48 + i ) ), cell.center + cell.edge );
                const float inside = 1 - cell.center / radius;
                if ( inside > 0 ) {
                    const float dome = std::sqrt( std::min( inside * 1.7F, 1.0F ) );
                    const float rough = getClouds( x, y, 6, 50, 3 );
                    point.height += dome * ( i == 0 ? 3.4F : 1.7F ) + rough * 0.5F;
                    const float tone = 0.40F + ( getNoise( cell.id, 7, 48 + i ) - 0.5F ) * 0.22F + ( rough - 0.5F ) * 0.45F;
                    const Rgb stone = look.wall.get( tone );
                    // Gray stones look colder than the earth.
                    const float gray = stone.r * 0.35F + stone.g * 0.45F + stone.b * 0.20F;
                    point.color = mix( stone, { gray, gray, gray * 1.02F }, 0.55F ) * ( 0.55F + 0.45F * dome );
                    point.gloss = 0.10F;
                }
                else if ( inside > -0.35F ) {
                    point.color = point.color * ( 1 + inside * 0.9F );
                }
            }

            // Roots go under and above the ground.
            const float rootMask = rise( 0.44F, 0.60F, getNoiseAt( x, y, 64, 51 ) );
            if ( rootMask > 0 ) {
                const float wave = getClouds( x, y, 64, 52, 3 );
                const float root = getLine( wave, 0.020F * rootMask );
                if ( root > 0 ) {
                    const float round = std::sqrt( root );
                    point.height += round * 3.0F;
                    const float bark = getNoiseAt( x, y, 2, 53 );
                    point.color = Rgb{ 92, 62, 38 } * ( 0.45F + round * 0.50F + bark * 0.35F );
                    point.gloss = 0.08F;
                }
                else {
                    const float shadow = getLine( wave, 0.040F * rootMask );
                    point.color = point.color * ( 1 - shadow * 0.7F );
                }
            }

            // Dry grass.
            const float grass = rise( 0.54F, 0.70F, getClouds( x, y, 48, 54, 3 ) );
            if ( grass > 0 ) {
                const float blades = getNoiseAt( x * 2, y, 2, 55 ) * 0.65F + getNoiseAt( x, y, 6, 56 ) * 0.35F;
                const float cover = rise( 0.62F, 0.78F, blades + grass * 0.34F );
                point.color = mix( point.color, look.floorSecond.get( 0.10F + blades * 0.85F ), cover );
                point.height += cover * blades * 1.8F;
                point.gloss *= 1 - cover;
            }
            return point;
        }

        // Smooth stones of a cave with glowing threads between them.
        Point getCave( const GroundLook & look, const float x, const float y )
        {
            const float bendX = x + ( getClouds( x, y, 32, 61, 2 ) - 0.5F ) * 26;
            const float bendY = y + ( getClouds( x, y, 32, 62, 2 ) - 0.5F ) * 26;
            const CellInfo cell = getCell( bendX, bendY, 32, 32, 0.95F, false, 63 );
            const float rough = getClouds( x, y, 16, 64, 4 );
            const float grain = getNoiseAt( x, y, 1.5F, 65 );
            const float dome = std::sqrt( std::clamp( cell.edge / 11, 0.0F, 1.0F ) );

            Point point;
            point.height = dome * 4.4F + rough * 2.6F + grain * 0.22F;
            const float tone = 0.12F + dome * 0.24F + ( rough - 0.5F ) * 0.60F + ( getNoise( cell.id, 1, 66 ) - 0.5F ) * 0.14F + ( grain - 0.5F ) * 0.06F;
            point.color = look.floor.get( tone );
            const float hue = getNoise( cell.id, 2, 66 ) - 0.5F;
            point.color = { point.color.r * ( 1 + hue * 0.36F ), point.color.g, point.color.b * ( 1 - hue * 0.16F ) };
            point.gloss = 0.46F * rise( 0.35F, 0.70F, rough );

            // Lichen.
            const float lichen = rise( 0.54F, 0.68F, getClouds( x, y, 48, 67, 4 ) );
            const float spots = getNoiseAt( x, y, 3, 68 );
            const float cover = lichen * rise( 0.25F, 0.65F, spots );
            point.color = mix( point.color, look.floorSecond.get( 0.12F + spots * 0.50F ), cover * 0.8F );
            point.height += cover * spots * 1.1F;
            point.gloss *= 1 - cover;

            // Glowing threads.
            const float power = rise( 0.50F, 0.66F, getClouds( x, y, 96, 69, 2 ) );
            const float thread = std::max( 1 - cell.edge / ( 0.5F + 1.1F * getNoiseAt( x, y, 12, 70 ) ), 0.0F ) * power;
            if ( thread > 0 ) {
                point.color = mix( point.color, look.glow, std::min( thread * 1.3F, 1.0F ) );
                point.glow = std::min( thread * 1.1F, 0.85F );
            }

            // Little caps which grow in groups.
            const CellInfo cap = getCell( x, y, 6, 6, 0.8F, false, 71 );
            const float group = rise( 0.50F, 0.72F, getNoiseAt( x, y, 24, 72 ) ) * ( 0.3F + power );
            if ( getNoise( cap.id, 3, 73 ) < group * 0.42F ) {
                const float radius = 0.9F + 1.3F * getNoise( cap.id, 4, 73 );
                const float inside = 1 - cap.center / radius;
                if ( inside > 0 ) {
                    const Rgb color = getNoise( cap.id, 5, 73 ) < 0.6F ? look.glow : Rgb{ 226, 120, 255 };
                    point.height += std::sqrt( inside ) * 2;
                    point.color = mix( color * 0.55F, color, inside );
                    point.glow = 0.35F + inside * 0.6F;
                    point.gloss = 0.5F;
                }
            }
            return point;
        }

        // Columns of basalt. Gaps between them are hot in some places.
        Point getBasalt( const GroundLook & look, const float x, const float y )
        {
            const float px = x + ( getNoiseAt( x, y, 12, 81 ) - 0.5F ) * 1.6F;
            const float py = y + ( getNoiseAt( x, y, 12, 82 ) - 0.5F ) * 1.6F;
            constexpr float rowSize{ static_cast<float>( patternSize ) / 14 };
            const CellInfo cell = getCell( px, py, 32, rowSize, 0.20F, true, 83 );
            const float level = getNoise( cell.id, 1, 84 );
            const float rough = getClouds( x, y, 12, 85, 4 );
            const float grain = getNoiseAt( x, y, 1.5F, 86 );
            const float heat = rise( 0.47F, 0.68F, getClouds( x, y, 96, 87, 3 ) );
            const float gap = 0.8F + heat * 0.8F * getNoiseAt( x, y, 12, 88 );
            const float inside = cell.edge - gap;

            Point point;
            if ( inside <= 0 ) {
                point.height = -3;
                const float middle = std::clamp( -inside / gap, 0.0F, 1.0F );
                const float hot = heat * ( 0.45F + 0.55F * middle ) * ( 0.6F + 0.4F * getNoiseAt( x, y, 6, 89 ) );
                point.color = mix( look.floor.dark * 0.4F, mix( { 190, 34, 6 }, look.glow, middle ), std::min( hot * 1.4F, 1.0F ) );
                point.glow = hot;
                return point;
            }

            const float edge = rise( 0, 2.4F, inside );
            // Rings of the surface of old columns.
            const float rings = getLine( std::fmod( cell.center * 0.13F + rough * 0.8F, 1.0F ), 0.12F ) * 0.4F;
            const float crack = getCrack( x, y, 90, 0.36F );
            point.height = edge * 2.6F + level * 1.6F + rough * 1.9F + grain * 0.30F - rings * 0.6F - crack * 1.6F
                           + ( cell.dx * ( getNoise( cell.id, 2, 84 ) - 0.5F ) + cell.dy * ( getNoise( cell.id, 3, 84 ) - 0.5F ) ) * 0.09F;
            const float tone = 0.26F + level * 0.20F + ( rough - 0.5F ) * 0.50F + ( grain - 0.5F ) * 0.12F - rings * 0.10F;
            point.color = look.floor.get( tone * ( 0.66F + 0.34F * edge ) * ( 1 - crack * 0.6F ) );
            point.gloss = 0.30F * rise( 0.40F, 0.65F, rough );

            // Edges are red-hot near lava.
            const float warm = heat * std::exp( -inside / 2.6F );
            point.color = mix( point.color, Rgb{ 176, 44, 14 }, warm * 0.75F );
            point.glow = warm * 0.34F;

            // Ash.
            const float ash = rise( 0.56F, 0.74F, getClouds( x, y, 64, 91, 4 ) ) * ( 1 - heat );
            point.color = mix( point.color, Rgb{ 116, 108, 108 } * ( 0.7F + grain * 0.5F ), ash * 0.55F );
            point.gloss *= 1 - ash;
            return point;
        }

        // Polished marble of two colors with gold.
        Point getMarble( const GroundLook & look, const float x, const float y )
        {
            const int32_t tileX = static_cast<int32_t>( std::floor( x / tileLength ) );
            const int32_t tileY = static_cast<int32_t>( std::floor( y / tileLength ) );
            const float inX = x - static_cast<float>( tileX ) * tileLength;
            const float inY = y - static_cast<float>( tileY ) * tileLength;
            const int32_t id = wrap( tileY, patternTiles ) * patternTiles + wrap( tileX, patternTiles );
            const bool isRed = ( ( tileX + tileY ) & 1 ) != 0;

            const float border = std::min( { inX, inY, tileLength - inX, tileLength - inY } );
            const float cornerX = std::min( inX, tileLength - inX );
            const float cornerY = std::min( inY, tileLength - inY );
            const float corner = cornerX + cornerY;

            // Veins bend a lot and are different in neighbouring plates.
            const float shift = static_cast<float>( id * 48 );
            const float bend = getClouds( x, y + shift, 48, 101, 3 );
            const float veins = getClouds( x + bend * 40, y + shift + bend * 26, 48, 102, 4 );
            const float vein = getLine( veins, 0.035F );
            const float thin = getLine( getClouds( x + shift, y + bend * 30, 24, 105, 3 ), 0.020F );
            const float cloud = getClouds( x, y + shift, 24, 103, 3 );
            const float worn = rise( 0.50F, 0.75F, getClouds( x, y, 64, 104, 4 ) );
            const float grain = getNoiseAt( x, y, 1.5F, 106 );

            Point point;
            const Ramp & ramp = isRed ? look.floorSecond : look.floor;
            point.color = ramp.get( 0.22F + cloud * 0.42F + vein * vein * 0.55F + thin * thin * 0.25F + ( grain - 0.5F ) * 0.05F );
            point.gloss = 0.90F - worn * 0.62F;
            point.height = 2.0F + ( grain - 0.5F ) * 0.15F * worn;

            const Ramp gold{ { 96, 56, 14 }, { 206, 150, 54 }, { 255, 230, 146 } };

            // Golden diamonds at corners.
            const float diamond = 8.5F - corner;
            if ( diamond > 0 ) {
                const float line = std::fabs( diamond - 1.7F );
                if ( diamond < 0.6F ) {
                    point.color = look.floor.dark;
                    point.height = 1.0F;
                    point.gloss = 0.1F;
                }
                else if ( line < 0.9F ) {
                    point.color = gold.get( 0.50F + ( cloud - 0.5F ) * 0.9F - worn * 0.22F );
                    point.height = 2.5F;
                    point.gloss = 0.85F;
                }
                else {
                    point.color = look.wallSecond.get( 0.34F + cloud * 0.3F );
                }
            }
            else {
                // Some plates have a frame of gold.
                const float frame = std::fabs( border - 7.0F );
                if ( getNoise( id, 1, 107 ) < 0.30F && frame < 0.8F && corner > 15 ) {
                    point.color = gold.get( 0.46F + ( cloud - 0.5F ) * 0.9F - worn * 0.25F );
                    point.height = 2.4F;
                    point.gloss = 0.85F;
                }
                if ( border < 0.55F ) {
                    point.color = point.color * 0.25F;
                    point.height = 1.0F;
                    point.gloss = 0.1F;
                }
                else {
                    point.height -= ( 1 - rise( 0.5F, 1.6F, border ) ) * 0.5F;
                }
            }

            const float crack = getCrack( x, y, 108, 0.40F );
            if ( crack > 0 ) {
                point.color = point.color * ( 1 - crack * 0.72F );
                point.height -= crack * 1.4F;
                point.gloss *= 1 - crack;
            }
            return point;
        }

        // ------------------------------------------------------------ Tops of walls

        Point getTopPoint( const int32_t lookId, const GroundLook & look, const float x, const float y )
        {
            const float rough = getClouds( x, y, 16, 201, 4 );
            const float grain = getNoiseAt( x, y, 1.5F, 205 );

            Point point;
            float inside = 0;
            float level = 0;
            float size = 3;

            switch ( lookId ) {
            case 1: {
                // Rows of bricks.
                const int32_t row = static_cast<int32_t>( std::floor( y / 8 ) );
                const float shifted = x + ( ( row & 1 ) != 0 ? 8.0F : 0.0F );
                const int32_t column = static_cast<int32_t>( std::floor( shifted / 16 ) );
                const float wobble = ( getNoiseAt( x, y, 6, 206 ) - 0.5F ) * 1.2F;
                inside = getInside( shifted + wobble, y + wobble, static_cast<float>( column ) * 16, static_cast<float>( row ) * 8,
                                    static_cast<float>( column + 1 ) * 16, static_cast<float>( row + 1 ) * 8, 2 )
                         - 0.6F;
                level = getNoise( wrap( column, patternSize / 16 ), wrap( row, patternSize / 8 ), 207 );
                size = 1.8F;
                break;
            }
            case 2: {
                point.height = rough * 5 + grain * 0.6F;
                point.color = look.top.get( 0.10F + rough * 0.65F + ( grain - 0.5F ) * 0.16F );
                const float grass = rise( 0.48F, 0.66F, getClouds( x, y, 48, 208, 3 ) );
                const float blades = getNoiseAt( x * 2, y, 2, 209 );
                point.color = mix( point.color, look.floorSecond.get( blades * 0.55F ) * 0.60F, grass * rise( 0.30F, 0.60F, blades ) );
                return point;
            }
            case 3: {
                const CellInfo cell = getCell( x + rough * 20, y - rough * 16, 32, 32, 0.95F, false, 210 );
                inside = cell.edge;
                level = getNoise( cell.id, 1, 211 );
                size = 10;
                break;
            }
            case 4: {
                constexpr float rowSize{ static_cast<float>( patternSize ) / 28 };
                const CellInfo cell = getCell( x, y, 16, rowSize, 0.25F, true, 212 );
                inside = cell.edge - 0.6F;
                level = getNoise( cell.id, 1, 213 );
                size = 1.8F;
                break;
            }
            case 5: {
                const float inX = x - std::floor( x / 24 ) * 24;
                const float inY = y - std::floor( y / 24 ) * 24;
                inside = std::min( { inX, inY, 24 - inX, 24 - inY } ) - 0.5F;
                level = 0.4F + getLine( getClouds( x + rough * 30, y, 48, 214, 4 ), 0.04F ) * 0.8F;
                size = 1.2F;
                point.gloss = 0.5F;
                break;
            }
            default: {
                const CellInfo cell = getCell( x + ( rough - 0.5F ) * 5, y + ( grain - 0.5F ), 24, 24, 0.8F, false, 215 );
                inside = cell.edge - 1.0F;
                level = getNoise( cell.id, 1, 216 );
                size = 4;
                break;
            }
            }

            if ( inside <= 0 ) {
                point.height = -1.4F + rough;
                point.color = look.top.get( 0.04F + rough * 0.12F );
                point.gloss = 0;
                return point;
            }
            const float edge = rise( 0, size, inside );
            point.height = edge * 1.9F + rough * 1.6F + grain * 0.2F + level * 0.6F;
            point.color = look.top.get( ( 0.26F + level * 0.18F + ( rough - 0.5F ) * 0.50F + ( grain - 0.5F ) * 0.08F ) * ( 0.55F + 0.45F * edge ) );
            return point;
        }

        // ------------------------------------------------------------ Faces of walls, 'y' is 0 .. wallFaceHeight.

        // One stone of a wall which consists of rows. The width is the usual width of a stone.
        float getStone( const float x, const float y, const float width, const float rowHeight, const float firstRow, const int32_t seed, int32_t & id )
        {
            const int32_t row = static_cast<int32_t>( std::floor( ( y - firstRow ) / rowHeight ) );
            const int32_t count = static_cast<int32_t>( static_cast<float>( patternSize ) / width + 0.5F );
            const float shifted = x + ( ( row & 1 ) != 0 ? width / 2 : 0.0F );
            int32_t column = static_cast<int32_t>( std::floor( shifted / width ) );
            const auto getBorder = [width, count, row, seed]( const int32_t index ) {
                return ( static_cast<float>( index ) + ( getNoise( wrap( index, count ), row, seed ) - 0.5F ) * 0.34F ) * width;
            };
            if ( shifted < getBorder( column ) ) {
                --column;
            }
            else if ( shifted >= getBorder( column + 1 ) ) {
                ++column;
            }
            id = row * 64 + wrap( column, count );
            const float top = firstRow + static_cast<float>( row ) * rowHeight;
            return getInside( shifted, y, getBorder( column ), top, getBorder( column + 1 ), top + rowHeight, 2.5F );
        }

        Point getMasonry( const Ramp & ramp, const float x, const float y, const float width, const float rowHeight, const float firstRow, const int32_t seed )
        {
            const float px = x + ( getNoiseAt( x, y, 6, seed + 1 ) - 0.5F ) * 1.5F;
            const float py = y + ( getNoiseAt( x, y, 6, seed + 2 ) - 0.5F ) * 1.3F;
            const float rough = getClouds( x, y, 12, seed + 3, 4 );
            const float grain = getNoiseAt( x, y, 1.5F, seed + 7 );
            int32_t id = 0;
            const float inside = getStone( px, py, width, rowHeight, firstRow, seed + 8, id ) - 0.7F - rise( 0.62F, 0.95F, getNoiseAt( x, y, 8, seed + 9 ) ) * 4;

            Point point;
            if ( inside <= 0 ) {
                point.height = -1.6F + rough * 0.8F;
                point.color = ramp.get( 0.03F + rough * 0.14F );
                return point;
            }
            const float edge = rise( 0, std::min( rowHeight * 0.28F, 3.0F ), inside );
            point.height = edge * 2.6F + rough * 2.0F + grain * 0.3F + getNoise( id, 1, seed ) * 0.8F;
            point.color = ramp.get( ( 0.46F + ( getNoise( id, 2, seed ) - 0.5F ) * 0.22F + ( rough - 0.5F ) * 0.55F + ( grain - 0.5F ) * 0.10F )
                                    * ( 0.62F + 0.38F * edge ) );
            point.gloss = 0.14F;
            return point;
        }

        Point getFacePoint( const int32_t lookId, const GroundLook & look, const float x, const float y )
        {
            const float fromBottom = faceLength - y;
            const int32_t tile = static_cast<int32_t>( std::floor( x / tileLength ) );
            const float inTile = x - static_cast<float>( tile ) * tileLength;

            Point point;

            switch ( lookId ) {
            case 1: {
                // Bones of the dead between rows of small bricks.
                if ( y > 10.5F && y < 25.5F ) {
                    const float inside = std::min( y - 10.5F, 25.5F - y );
                    point.color = look.wall.get( 0.02F + getNoiseAt( x, y, 6, 301 ) * 0.10F );
                    point.height = -3 - rise( 0, 2, inside ) * 2;

                    const int32_t number = static_cast<int32_t>( std::floor( x / 12 ) );
                    const int32_t id = wrap( number, patternSize / 12 );
                    if ( getNoise( id, 1, 302 ) < 0.86F ) {
                        const float dx = x - ( static_cast<float>( number ) + 0.5F ) * 12 - ( getNoise( id, 2, 302 ) - 0.5F ) * 2.0F;
                        const float dy = y - 17.0F - getNoise( id, 3, 302 ) * 1.2F;
                        const float skull = 1 - std::hypot( dx / 5.0F, dy / 5.2F );
                        const float jaw = std::min( 3.0F - std::fabs( dx ), std::min( dy - 2.0F, 7.6F - dy ) );
                        const float eyes = 1 - std::hypot( ( std::fabs( dx ) - 2.0F ) / 1.45F, ( dy - 0.9F ) / 1.55F );
                        const float nose = 1 - std::fabs( dx ) / 0.8F - std::fabs( dy - 3.4F ) / 1.3F;
                        const float old = getNoise( id, 4, 302 );
                        const Ramp bone{ { 44, 38, 24 }, { 142, 128, 92 }, { 224, 212, 170 } };
                        if ( skull > 0 || jaw > 0 ) {
                            const float round = skull > 0 ? std::sqrt( std::min( skull * 1.4F, 1.0F ) ) : 0.45F;
                            const float stains = getClouds( x, y, 4, 303, 2 );
                            point.height = -3 + round * 5;
                            point.color = bone.get( 0.18F + round * 0.46F - old * 0.16F + ( stains - 0.5F ) * 0.4F );
                            point.gloss = 0.22F;
                            if ( dy > 4.6F && std::fabs( std::fmod( dx + 9.0F, 1.5F ) - 0.75F ) < 0.25F ) {
                                point.color = point.color * 0.35F;
                            }
                            if ( eyes > 0 || nose > 0 ) {
                                point.color = Rgb{ 14, 12, 10 };
                                point.height = -4;
                                point.gloss = 0;
                            }
                        }
                    }
                    if ( inside < 2.4F ) {
                        point.color = point.color * ( 0.35F + inside * 0.27F );
                    }
                }
                else {
                    point = getMasonry( look.wall, x, y, 16, 6.0F, y < 11 ? -1.5F : 26.0F, 310 );
                }

                // Wet slime runs down.
                const float slime = rise( 0.50F, 0.66F, getNoiseAt( x, 0, 12, 304 ) * 0.7F + getNoiseAt( x, y, 3, 305 ) * 0.22F + fromBottom * 0.004F + 0.05F );
                const float end = 10 + 34 * getNoiseAt( x, 0, 6, 306 );
                const float cover = slime * rise( 0, 5, end - y );
                point.color = mix( point.color, look.wallSecond.get( 0.22F + getNoiseAt( x, y, 3, 307 ) * 0.42F ), cover * 0.82F );
                point.gloss = std::max( point.gloss, cover * 0.95F );
                break;
            }
            case 2: {
                // Layers of earth with stones.
                const float layers = getClouds( x, y * 5, 32, 321, 3 );
                const float rough = getClouds( x, y, 8, 325, 3 );
                point.height = layers * 3.5F + rough * 2.2F;
                point.color = look.floor.get( 0.10F + layers * 0.40F + ( rough - 0.5F ) * 0.40F );
                const CellInfo cell = getCell( x + rough * 3, y - rough * 3, 16, 16, 0.75F, false, 328 );
                if ( getNoise( cell.id, 1, 329 ) < 0.46F ) {
                    const float radius = std::min( 4.0F + 4.0F * getNoise( cell.id, 2, 329 ), cell.center + cell.edge );
                    const float inside = 1 - cell.center / radius;
                    if ( inside > 0 ) {
                        const float dome = std::sqrt( std::min( inside * 1.8F, 1.0F ) );
                        point.height += dome * 4;
                        const Rgb stone = look.wall.get( 0.26F + dome * 0.22F + ( rough - 0.5F ) * 0.5F );
                        const float gray = stone.r * 0.35F + stone.g * 0.45F + stone.b * 0.20F;
                        point.color = mix( stone, { gray, gray, gray }, 0.45F );
                        point.gloss = 0.1F;
                    }
                }

                // Thin roots hang from above.
                const float hang = getClouds( x + ( getNoiseAt( x, y, 12, 331 ) - 0.5F ) * 7, 0, 12, 330, 2 );
                const float root = getLine( hang, 0.030F ) * rise( 0, 6, 30 * getNoiseAt( x, 0, 24, 332 ) + 4 - y );
                if ( root > 0.05F ) {
                    point.height += root * 2.4F;
                    point.color = mix( point.color, Rgb{ 122, 88, 54 }, std::min( root * 1.6F, 1.0F ) );
                }

                // Posts and beams of the mine.
                const float post = 5.5F - std::fabs( x - std::floor( x / 96 ) * 96 - 48 );
                const float beam = std::min( y - 0.5F, 8.0F - y );
                if ( post > 0 || beam > 0 ) {
                    const bool isPost = post > 0 && !( beam > 0 );
                    const float along = isPost ? y : x;
                    const float across = isPost ? x : y;
                    const float grain = getNoiseAt( across * 2, along * 0.25F, 2, 333 ) * 0.6F + getNoiseAt( across * 4, along * 0.5F, 2, 334 ) * 0.4F;
                    const float inside = isPost ? post : beam;
                    const float round = rise( 0, 2.6F, inside );
                    point.height = 5 + round * 2.4F + grain * 0.8F;
                    const Ramp wood{ { 36, 20, 10 }, { 128, 82, 44 }, { 206, 154, 96 } };
                    point.color = wood.get( ( 0.18F + grain * 0.56F ) * ( 0.40F + 0.60F * round ) );
                    point.gloss = 0.08F;
                    if ( !isPost && post > 0 && std::hypot( post - 5.5F, y - 4.2F ) < 1.4F ) {
                        // An iron nail.
                        point.color = { 150, 150, 158 };
                        point.gloss = 0.8F;
                    }
                }
                else {
                    // Shadows of the wood.
                    const float shadow = std::max( rise( -4, 0, post ), rise( -5, 0, beam ) * 0.8F );
                    point.color = point.color * ( 1 - 0.55F * shadow );
                }
                break;
            }
            case 3: {
                // Folds of the rock and crystals at the bottom.
                const float rough = getClouds( x, y, 16, 341, 4 );
                const float folds = getClouds( x + ( rough - 0.5F ) * 14, y * 0.35F, 24, 345, 3 );
                const float grain = getNoiseAt( x, y, 1.5F, 348 );
                point.height = folds * 10 + rough * 3.5F + grain * 0.25F;
                point.color = look.wall.get( 0.04F + folds * 0.55F + ( rough - 0.5F ) * 0.40F + ( grain - 0.5F ) * 0.06F );
                point.gloss = 0.30F * rise( 0.45F, 0.70F, rough );

                const int32_t group = static_cast<int32_t>( std::floor( x / 24 ) );
                for ( int32_t neighbour = group - 1; neighbour <= group + 1; ++neighbour ) {
                    const int32_t id = wrap( neighbour, patternSize / 24 );
                    if ( getNoise( id, 1, 349 ) > 0.34F ) {
                        continue;
                    }
                    const bool isBlue = getNoise( id, 2, 349 ) < 0.6F;
                    const Rgb color = isBlue ? look.glow : Rgb{ 206, 110, 255 };
                    for ( int32_t i = 0; i < 4; ++i ) {
                        const float lean = ( static_cast<float>( i ) - 1.5F ) * 0.34F + ( getNoise( id, 3 + i, 349 ) - 0.5F ) * 0.22F;
                        const float length = 24 - std::fabs( lean ) * 18 + getNoise( id, 7 + i, 349 ) * 7;
                        const float baseX = ( static_cast<float>( neighbour ) + 0.5F ) * 24 + ( static_cast<float>( i ) - 1.5F ) * 2.2F;
                        const float up = fromBottom + 2;
                        const float along = up * std::cos( lean ) + ( x - baseX ) * std::sin( lean );
                        const float across = ( x - baseX ) * std::cos( lean ) - up * std::sin( lean );
                        const float half = std::min( 2.5F, ( length - along ) * 0.55F );
                        if ( along < 0 || half <= 0 || std::fabs( across ) >= half ) {
                            continue;
                        }
                        // Two faces: one is brighter.
                        const bool isBright = across < half * 0.15F;
                        point.height = 13 - std::fabs( across ) * 1.6F;
                        point.color = color * ( ( isBright ? 0.92F : 0.50F ) + 0.25F * along / length );
                        if ( half - std::fabs( across ) < 0.45F ) {
                            point.color = mix( point.color, { 255, 255, 255 }, 0.55F );
                        }
                        point.glow = isBright ? 0.62F : 0.42F;
                        point.gloss = 0.9F;
                    }
                }
                break;
            }
            case 4: {
                // Columns.
                constexpr float width{ 12 };
                const float bend = ( getNoiseAt( x, y, 12, 351 ) - 0.5F ) * 1.4F;
                const auto getBorder = []( const int32_t index ) {
                    return ( static_cast<float>( index ) + ( getNoise( wrap( index, patternSize / 12 ), 1, 352 ) - 0.5F ) * 0.5F ) * width;
                };
                int32_t column = static_cast<int32_t>( std::floor( ( x + bend ) / width ) );
                if ( x + bend < getBorder( column ) ) {
                    --column;
                }
                else if ( x + bend >= getBorder( column + 1 ) ) {
                    ++column;
                }
                const int32_t id = wrap( column, patternSize / 12 );
                const float left = getBorder( column );
                const float right = getBorder( column + 1 );
                const float part = ( x + bend - left ) / ( right - left );
                const float inside = std::min( x + bend - left, right - x - bend );
                const float rough = getClouds( x, y, 8, 353, 3 );
                // Three visible sides of the column.
                const int32_t side = part < 0.30F ? 0 : ( part < 0.74F ? 1 : 2 );
                point.height = side == 0 ? part * 14 : ( side == 1 ? 4.2F : ( 1 - part ) * 16 );
                point.height += rough * 1.5F + getNoise( id, 2, 352 ) * 2;
                const float tone = ( side == 0 ? 0.52F : ( side == 1 ? 0.38F : 0.22F ) ) + ( getNoise( id, 3, 352 ) - 0.5F ) * 0.14F + ( rough - 0.5F ) * 0.40F;
                point.color = look.wall.get( tone );
                point.gloss = 0.24F;

                // Every column is broken in several places.
                for ( int32_t i = 0; i < 2; ++i ) {
                    const float level = 6 + getNoise( id, 4 + i, 352 ) * 26 + std::fabs( part - 0.5F ) * -3.0F;
                    const float distance = std::fabs( y - level );
                    if ( distance < 0.6F ) {
                        point.color = point.color * 0.30F;
                        point.height -= 1.6F;
                    }
                }

                const float heat = rise( 0.44F, 0.70F, getNoiseAt( x, 0, 48, 354 ) ) * rise( 0.05F, 0.9F, y / faceLength );
                if ( inside < 0.55F + heat * 0.9F ) {
                    const float hot = heat * ( 1 - inside / ( 0.55F + heat * 0.9F ) );
                    point.height = -2;
                    point.color = mix( look.wall.dark * 0.35F, mix( { 200, 40, 8 }, look.glow, hot ), std::min( heat * 1.5F, 1.0F ) );
                    point.glow = heat * 0.85F;
                    point.gloss = 0;
                }
                else {
                    const float warm = heat * std::exp( -inside / 2.0F );
                    point.color = mix( point.color, Rgb{ 170, 44, 14 }, warm * 0.6F );
                    point.glow = warm * 0.3F;
                }
                break;
            }
            case 5: {
                // Marble plates in golden frames, columns between them.
                const Ramp gold{ { 90, 52, 14 }, { 206, 150, 54 }, { 255, 230, 146 } };
                const float cloud = getClouds( x, y, 16, 361, 3 );
                const float vein = getLine( getClouds( x + cloud * 26, y + cloud * 18, 32, 364, 4 ), 0.036F );
                const float fromColumn = std::min( inTile, tileLength - inTile );

                if ( y < 4.6F ) {
                    // The golden cornice.
                    const float round = 1 - std::fabs( y - 2.4F ) / 2.4F;
                    point.color = gold.get( 0.16F + round * 0.55F + ( cloud - 0.5F ) * 0.35F );
                    point.height = 6 + round * 2.4F;
                    point.gloss = 0.85F;
                    if ( std::fmod( x, 4.0F ) < 0.8F && y > 1.4F ) {
                        point.color = point.color * 0.45F;
                    }
                }
                else if ( fromBottom < 6.0F ) {
                    point.color = look.floor.get( 0.30F + cloud * 0.35F + vein * 0.5F ) * ( fromBottom > 5.2F ? 1.7F : 1.0F );
                    point.height = 6 + std::min( fromBottom, 1.0F );
                    point.gloss = 0.7F;
                }
                else if ( fromColumn < 5.5F ) {
                    // A round column.
                    const float dx = inTile < tileLength / 2 ? inTile : inTile - tileLength;
                    const float round = std::sqrt( std::max( 1 - dx * dx / 30.0F, 0.0F ) );
                    const float flute = 0.5F + 0.5F * std::cos( std::asin( std::clamp( dx / 5.6F, -1.0F, 1.0F ) ) * 7 );
                    point.height = 3 + round * 6 - ( 1 - flute ) * 0.5F;
                    point.color = look.floor.get( 0.18F + round * 0.34F + flute * 0.16F + vein * 0.25F );
                    point.gloss = 0.75F;
                    if ( y < 8.6F || fromBottom < 9.0F ) {
                        point.color = gold.get( 0.14F + round * 0.52F );
                        point.gloss = 0.85F;
                    }
                }
                else {
                    const float inside = std::min( { fromColumn - 5.5F, y - 4.6F, fromBottom - 6.0F } );
                    point.color = look.wall.get( 0.18F + cloud * 0.42F + vein * vein * 0.60F );
                    point.height = 2;
                    point.gloss = 0.72F;
                    if ( std::fabs( inside - 3.4F ) < 0.75F ) {
                        point.color = gold.get( 0.44F + ( cloud - 0.5F ) * 0.7F );
                        point.height = 3.2F;
                        point.gloss = 0.85F;
                    }
                    else if ( inside < 2.0F ) {
                        point.color = point.color * ( 0.50F + inside * 0.25F );
                    }
                }
                break;
            }
            default: {
                point = getMasonry( look.wall, x, y, 24, faceLength / 3, 0, 371 );
                const float tufts = getNoiseAt( x, y, 2, 381 ) * 0.6F + getNoiseAt( x, y, 4, 382 ) * 0.4F;
                const float moss = rise( 0.52F, 0.74F, getClouds( x, y, 24, 383, 3 ) * 0.75F + ( y / faceLength ) * 0.34F );
                const float cover = moss * rise( 0.25F, 0.60F, tufts + moss * 0.2F );
                point.color = mix( point.color, look.wallSecond.get( 0.12F + tufts * 0.62F ), cover );
                point.height += cover * tufts * 1.6F;
                point.gloss *= 1 - cover;
                break;
            }
            }

            // The top hangs over the wall and the bottom is darker as well.
            const float shadow = std::min( 0.42F + y * 0.13F, 1.0F ) * std::min( 0.60F + fromBottom * 0.05F, 1.0F );
            point.color = point.color * ( shadow + ( 1 - shadow ) * std::min( point.glow, 1.0F ) );
            point.gloss *= shadow;
            return point;
        }

        // Cracks run from the center of every tile, some stones have already fallen out.
        void addBreak( Point & point, const float x, const float y, const float centerY )
        {
            const int32_t tile = static_cast<int32_t>( std::floor( x / tileLength ) );
            const float dx = x - ( static_cast<float>( tile ) + 0.5F ) * tileLength;
            const float dy = y - centerY;
            const float distance = std::hypot( dx, dy * 1.2F );
            const float noise = getNoiseAt( x, y, 4, 391 );

            const float hole = distance - 5.0F - noise * 6.0F;
            if ( hole < 0 ) {
                point.color = point.color * ( 0.10F + 0.10F * noise );
                point.height = -4;
                point.gloss = 0;
                point.glow = 0;
                return;
            }

            for ( int32_t i = 0; i < 7; ++i ) {
                const float angle = static_cast<float>( i ) * 0.8976F + getNoise( wrap( tile, patternTiles ), i, 392 ) * 0.7F;
                const float along = dx * std::cos( angle ) + dy * std::sin( angle );
                if ( along < 0 || along > 25 ) {
                    continue;
                }
                const float bend = ( getSmoothNoise( along / 4, static_cast<float>( i ) + 0.5F, 1024, 393 ) - 0.5F ) * 7;
                const float across = std::fabs( dy * std::cos( angle ) - dx * std::sin( angle ) - bend );
                const float width = 1.7F * ( 1 - along / 26 );
                if ( across < width ) {
                    const float power = 1 - across / width;
                    point.color = point.color * ( 1 - 0.85F * std::min( power * 1.6F, 1.0F ) );
                    point.height -= power * 2.6F;
                    point.gloss *= 1 - power;
                }
            }
        }

        // ------------------------------------------------------------ From points to pixels

        uint32_t packColor( const Rgb & color, const float glow )
        {
            const auto toByte = []( const float value ) { return static_cast<uint32_t>( std::clamp( value + 0.5F, 0.0F, 255.0F ) ); };
            return ( toByte( glow * 255 ) << 24U ) | ( toByte( color.r ) << 16U ) | ( toByte( color.g ) << 8U ) | toByte( color.b );
        }

        Rgb unpackColor( const uint32_t color )
        {
            return { static_cast<float>( ( color >> 16U ) & 255U ), static_cast<float>( ( color >> 8U ) & 255U ), static_cast<float>( color & 255U ) };
        }

        // Multiplies the color. The light of the pixel itself is not changed.
        uint32_t shade( const uint32_t color, const float value )
        {
            const uint32_t power = static_cast<uint32_t>( std::clamp( value, 0.0F, 4.0F ) * 256 );
            const uint32_t red = std::min( ( ( ( color >> 16U ) & 255U ) * power ) >> 8U, 255U );
            const uint32_t green = std::min( ( ( ( color >> 8U ) & 255U ) * power ) >> 8U, 255U );
            const uint32_t blue = std::min( ( ( color & 255U ) * power ) >> 8U, 255U );
            return ( color & 0xFF000000U ) | ( red << 16U ) | ( green << 8U ) | blue;
        }

        uint32_t setGloss( const uint32_t shape, const float gloss )
        {
            return ( shape & 0xFFFFFFU ) | ( static_cast<uint32_t>( std::clamp( gloss, 0.0F, 1.0F ) * 253 ) << 24U );
        }

        // Makes a pattern from a function. Slopes are found from differences of heights, low places get less light.
        GroundPixels makePattern( const int32_t scale, const int32_t heightInArt, const std::function<Point( float, float )> & getPoint, const bool isRepeatedVertically )
        {
            GroundPixels result;
            result.resize( patternSize * scale, heightInArt * scale );
            const int32_t width = result.width;
            const int32_t height = result.height;

            std::vector<float> heights( result.colors.size() );
            const float step = 1.0F / static_cast<float>( scale );

            runParallel( height, [&result, &heights, &getPoint, width, step]( const int32_t y ) {
                for ( int32_t x = 0; x < width; ++x ) {
                    const Point point = getPoint( ( static_cast<float>( x ) + 0.5F ) * step, ( static_cast<float>( y ) + 0.5F ) * step );
                    const size_t index = result.getIndex( x, y );
                    heights[index] = point.height;
                    result.colors[index] = packColor( point.color, point.glow );
                    result.shapes[index] = setGloss( 0, point.gloss );
                }
            } );

            runParallel( height, [&result, &heights, width, height, scale, isRepeatedVertically]( const int32_t y ) {
                const auto getRow = [&heights, width, height, isRepeatedVertically]( const int32_t row ) {
                    const int32_t place = isRepeatedVertically ? wrap( row, height ) : std::clamp( row, 0, height - 1 );
                    return heights.data() + static_cast<ptrdiff_t>( place ) * width;
                };
                const float * current = getRow( y );
                const float * above = getRow( y - 1 );
                const float * below = getRow( y + 1 );
                const int32_t distance = 2 * scale + scale / 2;
                const float * farAbove = getRow( y - distance );
                const float * farBelow = getRow( y + distance );
                // The strength does not depend on the number of pixels.
                const float power = static_cast<float>( scale ) * 0.5F * 0.62F * 127;

                for ( int32_t x = 0; x < width; ++x ) {
                    const int32_t left = x == 0 ? width - 1 : x - 1;
                    const int32_t right = x == width - 1 ? 0 : x + 1;
                    const float slopeX = ( current[left] - current[right] ) * power;
                    const float slopeY = ( above[x] - below[x] ) * power;
                    // Steep walls of stones would have only two colors without this.
                    const float length = std::sqrt( slopeX * slopeX + slopeY * slopeY );
                    const float limit = length > 1 ? 118 * length / ( length + 70 ) / length : 1.0F;

                    const int32_t farLeft = wrap( x - distance, width );
                    const int32_t farRight = wrap( x + distance, width );
                    const float around = ( current[farLeft] + current[farRight] + farAbove[x] + farBelow[x] ) * 0.25F;
                    const float open = std::clamp( 1 + ( current[x] - around ) * 0.16F, 0.45F, 1.15F );

                    const size_t index = result.getIndex( x, y );
                    const float glow = static_cast<float>( result.colors[index] >> 24U ) / 255.0F;
                    result.colors[index] = shade( result.colors[index], open + ( 1 - open ) * glow );

                    const uint32_t normalX = static_cast<uint32_t>( 128 + static_cast<int32_t>( slopeX * limit ) );
                    const uint32_t normalY = static_cast<uint32_t>( 128 + static_cast<int32_t>( slopeY * limit ) );
                    const uint32_t level = static_cast<uint32_t>( std::clamp( ( current[x] + 4 ) * 16, 0.0F, 255.0F ) );
                    result.shapes[index] |= ( level << 16U ) | ( normalX << 8U ) | normalY;
                }
            } );

            return result;
        }

        std::vector<uint32_t> makeWaves()
        {
            struct Wave
            {
                float x{ 0 };
                float y{ 0 };
                float shift{ 0 };
                float power{ 0 };
            };

            // Waves of different directions which are repeated after the size of the image.
            std::vector<Wave> list;
            float total = 0;
            for ( int32_t i = 0; i < 14; ++i ) {
                const float angle = getNoise( i, 1, 401 ) * 6.283F;
                const float count = 3.0F + static_cast<float>( i ) * 0.95F;
                Wave wave;
                wave.x = std::round( std::cos( angle ) * count );
                wave.y = std::round( std::sin( angle ) * count );
                wave.shift = getNoise( i, 2, 401 ) * 6.283F;
                wave.power = 1.0F / ( 0.6F + count * 0.16F );
                total += wave.power;
                list.push_back( wave );
            }

            std::vector<uint32_t> result( static_cast<size_t>( Ground::waveSize ) * static_cast<size_t>( Ground::waveSize ) );
            runParallel( Ground::waveSize, [&result, &list, total]( const int32_t y ) {
                constexpr float turn{ 6.2831853F / static_cast<float>( Ground::waveSize ) };
                for ( int32_t x = 0; x < Ground::waveSize; ++x ) {
                    float height = 0;
                    float slopeX = 0;
                    float slopeY = 0;
                    for ( const Wave & wave : list ) {
                        const float angle = ( wave.x * static_cast<float>( x ) + wave.y * static_cast<float>( y ) ) * turn + wave.shift;
                        height += std::sin( angle ) * wave.power;
                        const float slope = std::cos( angle ) * wave.power * 0.16F;
                        slopeX -= slope * wave.x;
                        slopeY -= slope * wave.y;
                    }
                    const auto toByte = [total]( const float value ) {
                        return static_cast<uint32_t>( std::clamp( value / total * 260.0F + 128.0F, 0.0F, 255.0F ) );
                    };
                    result[static_cast<size_t>( y ) * static_cast<size_t>( Ground::waveSize ) + static_cast<size_t>( x )]
                        = ( toByte( height ) << 16U ) | ( toByte( slopeX ) << 8U ) | toByte( slopeY );
                }
            } );
            return result;
        }

        std::vector<float> makeClouds()
        {
            std::vector<float> result( static_cast<size_t>( Ground::cloudSize ) * static_cast<size_t>( Ground::cloudSize ) );
            runParallel( Ground::cloudSize, [&result]( const int32_t y ) {
                for ( int32_t x = 0; x < Ground::cloudSize; ++x ) {
                    float sum = 0;
                    float total = 0;
                    float power = 1;
                    int32_t cell = 32;
                    for ( int32_t i = 0; i < 4; ++i ) {
                        sum += getSmoothNoise( static_cast<float>( x ) / static_cast<float>( cell ), static_cast<float>( y ) / static_cast<float>( cell ),
                                               Ground::cloudSize / cell, 411 + i )
                               * power;
                        total += power;
                        power *= 0.55F;
                        cell /= 2;
                    }
                    result[static_cast<size_t>( y ) * static_cast<size_t>( Ground::cloudSize ) + static_cast<size_t>( x )] = sum / total;
                }
            } );
            return result;
        }

        // ------------------------------------------------------------ Threads

        class Workers
        {
        public:
            Workers()
            {
                const uint32_t cores = std::thread::hardware_concurrency();
                // One of them is the thread which calls run().
                const uint32_t count = std::clamp( cores, 1U, 6U ) - 1;
                for ( uint32_t i = 0; i < count; ++i ) {
                    try {
                        _threads.emplace_back( [this]() { _work(); } );
                    }
                    catch ( const std::system_error & ) {
                        // It is slower without other threads but everything works.
                        break;
                    }
                }
            }

            Workers( const Workers & ) = delete;
            Workers & operator=( const Workers & ) = delete;

            ~Workers()
            {
                {
                    const std::scoped_lock<std::mutex> lock( _mutex );
                    _isStopping = true;
                }
                _start.notify_all();
                for ( std::thread & thread : _threads ) {
                    thread.join();
                }
            }

            void run( const int32_t count, const std::function<void( const int32_t )> & task )
            {
                if ( _threads.empty() || count < 2 ) {
                    for ( int32_t i = 0; i < count; ++i ) {
                        task( i );
                    }
                    return;
                }

                {
                    const std::scoped_lock<std::mutex> lock( _mutex );
                    _task = &task;
                    _count = count;
                    _next = 0;
                    _busy = _threads.size();
                    ++_number;
                }
                _start.notify_all();

                _doTasks( task, count );

                std::unique_lock<std::mutex> lock( _mutex );
                _finish.wait( lock, [this]() { return _busy == 0; } );
                _task = nullptr;
            }

        private:
            void _doTasks( const std::function<void( const int32_t )> & task, const int32_t count )
            {
                for ( int32_t i = _next++; i < count; i = _next++ ) {
                    task( i );
                }
            }

            void _work()
            {
                uint32_t number = 0;
                while ( true ) {
                    const std::function<void( const int32_t )> * task = nullptr;
                    int32_t count = 0;
                    {
                        std::unique_lock<std::mutex> lock( _mutex );
                        _start.wait( lock, [this, number]() { return _isStopping || _number != number; } );
                        if ( _isStopping ) {
                            return;
                        }
                        number = _number;
                        task = _task;
                        count = _count;
                    }

                    _doTasks( *task, count );

                    {
                        const std::scoped_lock<std::mutex> lock( _mutex );
                        --_busy;
                    }
                    _finish.notify_one();
                }
            }

            std::mutex _mutex;
            std::condition_variable _start;
            std::condition_variable _finish;
            const std::function<void( const int32_t )> * _task{ nullptr };
            int32_t _count{ 0 };
            std::atomic<int32_t> _next{ 0 };
            size_t _busy{ 0 };
            uint32_t _number{ 0 };
            bool _isStopping{ false };
            // It must be the last one: threads use everything above.
            std::vector<std::thread> _threads;
        };
    }

    void runParallel( const int32_t count, const std::function<void( const int32_t )> & task )
    {
        static Workers workers;
        workers.run( count, task );
    }

    float getSmoothNoise( const float x, const float y, const int32_t period, const int32_t seed )
    {
        const int32_t left = static_cast<int32_t>( std::floor( x ) );
        const int32_t top = static_cast<int32_t>( std::floor( y ) );
        float dx = x - static_cast<float>( left );
        float dy = y - static_cast<float>( top );
        dx = dx * dx * ( 3 - 2 * dx );
        dy = dy * dy * ( 3 - 2 * dy );

        const int32_t x0 = wrap( left, period );
        const int32_t y0 = wrap( top, period );
        const int32_t x1 = x0 + 1 == period ? 0 : x0 + 1;
        const int32_t y1 = y0 + 1 == period ? 0 : y0 + 1;
        const float a = getNoise( x0, y0, seed );
        const float b = getNoise( x1, y0, seed );
        const float c = getNoise( x0, y1, seed );
        const float d = getNoise( x1, y1, seed );
        return ( a * ( 1 - dx ) + b * dx ) * ( 1 - dy ) + ( c * ( 1 - dx ) + d * dx ) * dy;
    }

    int32_t getGroundLookId( const int32_t depth )
    {
        return ( std::max( depth, 1 ) - 1 ) % groundLookCount;
    }

    const GroundLook & getGroundLook( const int32_t lookId )
    {
        static const std::array<GroundLook, groundLookCount> looks = []() {
            std::array<GroundLook, groundLookCount> result;

            // An old crypt: cold gray slabs with moss, a bluish mist.
            GroundLook & crypt = result[0];
            crypt.floor = { { 22, 25, 34 }, { 98, 104, 118 }, { 188, 192, 198 } };
            crypt.floorSecond = { { 14, 26, 14 }, { 66, 96, 48 }, { 150, 176, 104 } };
            crypt.wall = { { 20, 23, 32 }, { 108, 112, 124 }, { 206, 208, 208 } };
            crypt.wallSecond = { { 14, 26, 14 }, { 62, 92, 46 }, { 142, 170, 100 } };
            crypt.top = { { 8, 10, 16 }, { 42, 48, 64 }, { 96, 104, 124 } };
            crypt.water = { { 4, 18, 30 }, { 22, 70, 92 }, { 150, 214, 224 } };
            crypt.glow = { 150, 200, 255 };
            crypt.abyss = { 10, 16, 28 };
            crypt.explored = { 0.16F, 0.20F, 0.30F };
            crypt.visible = { 0.24F, 0.28F, 0.39F };
            crypt.torchNear = { 1.38F, 1.06F, 0.70F };
            crypt.torchMiddle = { 1.10F, 0.76F, 0.46F };
            crypt.torchFar = { 0.58F, 0.36F, 0.25F };
            crypt.fog = { 150, 172, 214 };
            crypt.fogDensity = 0.46F;
            crypt.fogSize = 96;
            crypt.fogSpeedX = 9;
            crypt.fogSpeedY = 3;
            crypt.fogGlow = 0.05F;
            crypt.mote = { 196, 204, 220 };
            crypt.moteCount = 26;
            crypt.moteSpeed = 3;

            // Flooded catacombs: small green bricks, puddles, walls of skulls.
            GroundLook & catacombs = result[1];
            catacombs.floor = { { 8, 24, 26 }, { 62, 94, 86 }, { 164, 192, 170 } };
            catacombs.floorSecond = { { 10, 30, 12 }, { 60, 104, 40 }, { 146, 190, 88 } };
            catacombs.wall = { { 14, 24, 22 }, { 84, 100, 84 }, { 186, 196, 160 } };
            catacombs.wallSecond = { { 8, 34, 14 }, { 50, 112, 46 }, { 150, 206, 96 } };
            catacombs.top = { { 5, 14, 15 }, { 26, 52, 50 }, { 74, 108, 98 } };
            catacombs.water = { { 2, 24, 22 }, { 18, 84, 70 }, { 160, 232, 190 } };
            catacombs.glow = { 120, 255, 160 };
            catacombs.abyss = { 6, 28, 22 };
            catacombs.explored = { 0.12F, 0.22F, 0.21F };
            catacombs.visible = { 0.19F, 0.31F, 0.29F };
            catacombs.torchNear = { 1.30F, 1.12F, 0.72F };
            catacombs.torchMiddle = { 1.00F, 0.84F, 0.48F };
            catacombs.torchFar = { 0.44F, 0.42F, 0.27F };
            catacombs.fog = { 128, 200, 160 };
            catacombs.fogDensity = 0.52F;
            catacombs.fogSize = 120;
            catacombs.fogSpeedX = -6;
            catacombs.fogSpeedY = 4;
            catacombs.fogGlow = 0.07F;
            catacombs.mote = { 170, 255, 170 };
            catacombs.moteCount = 14;
            catacombs.moteSpeed = -5;
            catacombs.isMoteGlowing = true;

            // An abandoned mine: brown earth with roots, wooden posts and dust.
            GroundLook & mine = result[2];
            mine.floor = { { 40, 21, 9 }, { 138, 90, 50 }, { 218, 168, 110 } };
            mine.floorSecond = { { 30, 32, 8 }, { 112, 108, 38 }, { 196, 184, 92 } };
            mine.wall = { { 32, 19, 12 }, { 122, 88, 60 }, { 214, 174, 126 } };
            mine.wallSecond = mine.floorSecond;
            mine.top = { { 16, 10, 5 }, { 62, 43, 26 }, { 116, 88, 56 } };
            mine.water = { { 4, 18, 30 }, { 14, 82, 112 }, { 150, 222, 226 } };
            mine.glow = { 255, 200, 110 };
            mine.abyss = { 20, 12, 6 };
            mine.explored = { 0.22F, 0.19F, 0.17F };
            mine.visible = { 0.34F, 0.30F, 0.26F };
            mine.torchNear = { 1.32F, 1.08F, 0.76F };
            mine.torchMiddle = { 1.08F, 0.80F, 0.50F };
            mine.torchFar = { 0.58F, 0.39F, 0.25F };
            mine.fog = { 220, 178, 122 };
            mine.fogDensity = 0.28F;
            mine.fogSize = 192;
            mine.fogSpeedX = 14;
            mine.fogSpeedY = -3;
            mine.fogGlow = 0.02F;
            mine.mote = { 255, 226, 170 };
            mine.moteCount = 44;
            mine.moteSpeed = 5;

            // Mushroom caves: violet rock with glowing threads and crystals.
            GroundLook & cave = result[3];
            cave.floor = { { 17, 11, 36 }, { 78, 60, 122 }, { 162, 140, 206 } };
            cave.floorSecond = { { 8, 30, 42 }, { 34, 104, 116 }, { 120, 214, 206 } };
            cave.wall = { { 18, 12, 38 }, { 86, 64, 132 }, { 180, 154, 220 } };
            cave.wallSecond = cave.floorSecond;
            cave.top = { { 8, 5, 20 }, { 38, 28, 68 }, { 84, 68, 128 } };
            cave.water = { { 8, 10, 46 }, { 30, 70, 150 }, { 150, 230, 255 } };
            cave.glow = { 70, 240, 226 };
            cave.abyss = { 20, 60, 90 };
            cave.abyssGlow = 0.35F;
            cave.explored = { 0.17F, 0.15F, 0.33F };
            cave.visible = { 0.25F, 0.23F, 0.45F };
            cave.torchNear = { 1.26F, 1.00F, 0.84F };
            cave.torchMiddle = { 0.98F, 0.68F, 0.62F };
            cave.torchFar = { 0.46F, 0.30F, 0.40F };
            cave.fog = { 146, 120, 232 };
            cave.fogDensity = 0.46F;
            cave.fogSize = 128;
            cave.fogSpeedX = 5;
            cave.fogSpeedY = 7;
            cave.fogGlow = 0.12F;
            cave.mote = { 110, 255, 236 };
            cave.moteCount = 44;
            cave.moteSpeed = -9;
            cave.isMoteGlowing = true;

            // Basalt columns above lava, smoke.
            GroundLook & basalt = result[4];
            basalt.floor = { { 13, 12, 15 }, { 66, 63, 70 }, { 146, 140, 144 } };
            basalt.floorSecond = { { 60, 8, 4 }, { 150, 40, 14 }, { 236, 140, 50 } };
            basalt.wall = { { 14, 12, 14 }, { 80, 72, 74 }, { 172, 158, 154 } };
            basalt.wallSecond = basalt.floorSecond;
            basalt.top = { { 7, 6, 8 }, { 36, 32, 37 }, { 84, 76, 80 } };
            basalt.water = { { 6, 16, 40 }, { 18, 74, 140 }, { 170, 214, 250 } };
            basalt.glow = { 255, 168, 44 };
            basalt.abyss = { 200, 52, 10 };
            basalt.abyssGlow = 0.75F;
            basalt.explored = { 0.26F, 0.16F, 0.15F };
            basalt.visible = { 0.40F, 0.26F, 0.23F };
            basalt.torchNear = { 1.42F, 1.08F, 0.74F };
            basalt.torchMiddle = { 1.12F, 0.76F, 0.50F };
            basalt.torchFar = { 0.64F, 0.36F, 0.25F };
            basalt.fog = { 150, 122, 116 };
            basalt.fogDensity = 0.44F;
            basalt.fogSize = 110;
            basalt.fogSpeedX = 4;
            basalt.fogSpeedY = -16;
            basalt.fogGlow = 0.05F;
            basalt.mote = { 255, 150, 50 };
            basalt.moteCount = 40;
            basalt.moteSpeed = -24;
            basalt.isMoteGlowing = true;

            // The palace of the last master: black and red marble with gold.
            GroundLook & palace = result[5];
            palace.floor = { { 12, 9, 14 }, { 54, 44, 56 }, { 170, 148, 160 } };
            palace.floorSecond = { { 44, 5, 10 }, { 142, 28, 34 }, { 236, 128, 104 } };
            palace.wall = { { 34, 5, 11 }, { 126, 26, 36 }, { 226, 120, 100 } };
            palace.wallSecond = { { 40, 10, 40 }, { 112, 40, 110 }, { 210, 130, 200 } };
            palace.top = { { 9, 5, 9 }, { 44, 24, 34 }, { 104, 62, 74 } };
            palace.water = { { 34, 2, 8 }, { 124, 14, 24 }, { 255, 150, 120 } };
            palace.glow = { 255, 210, 110 };
            palace.abyss = { 90, 8, 24 };
            palace.abyssGlow = 0.4F;
            palace.explored = { 0.25F, 0.15F, 0.20F };
            palace.visible = { 0.40F, 0.26F, 0.31F };
            palace.torchNear = { 1.40F, 1.10F, 0.76F };
            palace.torchMiddle = { 1.12F, 0.78F, 0.52F };
            palace.torchFar = { 0.60F, 0.35F, 0.28F };
            palace.fog = { 206, 84, 92 };
            palace.fogDensity = 0.34F;
            palace.fogSize = 150;
            palace.fogSpeedX = -8;
            palace.fogSpeedY = -5;
            palace.fogGlow = 0.05F;
            palace.mote = { 255, 214, 130 };
            palace.moteCount = 30;
            palace.moteSpeed = -7;
            palace.isMoteGlowing = true;

            return result;
        }();

        return looks[static_cast<size_t>( std::clamp( lookId, 0, groundLookCount - 1 ) )];
    }

    Drip getDrip( const Pos & pos, const float seconds )
    {
        // Every tile has its own rhythm.
        const float period = 2.6F + getNoise( pos.x, pos.y, 951 ) * 3.4F;
        const float moment = seconds / period + getNoise( pos.x, pos.y, 952 );
        const int32_t number = static_cast<int32_t>( std::floor( moment ) );

        Drip drip;
        // Not every drop comes.
        drip.isActive = getNoise( pos.x * 31 + number, pos.y * 17 - number, 953 ) < 0.6F;
        drip.x = 24 + ( getNoise( pos.x + number * 7, pos.y, 954 ) - 0.5F ) * 18;
        drip.y = 26 + ( getNoise( pos.x, pos.y + number * 5, 955 ) - 0.5F ) * 16;
        drip.time = ( moment - std::floor( moment ) ) * period - dripFallTime;
        return drip;
    }

    // ---------------------------------------------------------------- Ground

    void Ground::setup( const int32_t lookId, const int32_t scale )
    {
        if ( lookId == _lookId && scale == _scale ) {
            return;
        }

        if ( _waves.empty() ) {
            _waves = makeWaves();
            _clouds = makeClouds();
        }

        _lookId = lookId;
        _scale = scale;

        const GroundLook & look = getGroundLook( lookId );

        using Function = Point ( * )( const GroundLook &, const float, const float );
        static constexpr std::array<Function, groundLookCount> floors{ getFlagstone, getHerringbone, getEarth, getCave, getBasalt, getMarble };
        const Function getFloorPoint = floors[static_cast<size_t>( lookId )];

        _floor = makePattern( scale, patternSize, [&look, getFloorPoint]( const float x, const float y ) { return getFloorPoint( look, x, y ); }, true );
        _top = makePattern( scale, patternSize, [&look, lookId]( const float x, const float y ) { return getTopPoint( lookId, look, x, y ); }, true );
        _face = makePattern( scale, wallFaceHeight, [&look, lookId]( const float x, const float y ) { return getFacePoint( lookId, look, x, y ); }, false );
        _crackedFace = makePattern(
            scale, wallFaceHeight,
            [&look, lookId]( const float x, const float y ) {
                Point point = getFacePoint( lookId, look, x, y );
                addBreak( point, x, y, faceLength * 0.46F );
                return point;
            },
            false );
    }

    void Ground::animate( uint32_t * colors, uint32_t * shapes, const int32_t count, const fheroes2::Point & place, const fheroes2::Point & camera,
                          const float seconds ) const
    {
        const GroundLook & look = getLook();
        const float step = 1.0F / static_cast<float>( _scale );
        const float speed = static_cast<float>( _scale );
        const auto getShift = [seconds]( const float value ) { return static_cast<int32_t>( std::fmod( seconds * value, static_cast<float>( waveSize ) ) ); };

        const uint32_t * waves = _waves.data();
        const auto getWaves = [waves]( const int32_t x, const int32_t y ) {
            constexpr uint32_t mask{ static_cast<uint32_t>( waveSize ) - 1U };
            return waves[( static_cast<uint32_t>( y ) & mask ) * static_cast<uint32_t>( waveSize ) + ( static_cast<uint32_t>( x ) & mask )];
        };
        const int32_t firstX = place.x + getShift( 2.5F * speed );
        const int32_t firstY = place.y + getShift( 1.5F * speed );
        const int32_t secondX = getShift( 2 * speed ) + 100 - place.x;
        const int32_t secondY = place.y - getShift( 2 * speed ) + 200;

        const float artY = ( static_cast<float>( place.y ) + 0.5F ) * step;
        const int32_t tileY = static_cast<int32_t>( artY ) / tileSize;
        int32_t dripTile = -1;
        Drip drip;

        for ( int32_t i = 0; i < count; ++i ) {
            const uint32_t gloss = shapes[i] >> 24U;
            if ( gloss == waterGloss ) {
                // The surface is calm: it only breathes a little, so reflections of light are soft.
                const uint32_t first = getWaves( firstX + i, firstY );
                const uint32_t second = getWaves( secondX - i, secondY );
                const float height = static_cast<float>( static_cast<int32_t>( first >> 16U ) + static_cast<int32_t>( second >> 16U ) - 256 ) * ( 1 / 128.0F );
                float slopeX = static_cast<float>( static_cast<int32_t>( ( first >> 8U ) & 255U ) - static_cast<int32_t>( ( second >> 8U ) & 255U ) ) * 0.10F;
                float slopeY = static_cast<float>( static_cast<int32_t>( first & 255U ) + static_cast<int32_t>( second & 255U ) - 256 ) * 0.10F;
                float power = 0.035F + height * 0.03F;

                // Rings after drops.
                const float artX = ( static_cast<float>( place.x + i ) + 0.5F ) * step;
                const int32_t tileX = static_cast<int32_t>( artX ) / tileSize;
                if ( tileX != dripTile ) {
                    dripTile = tileX;
                    drip = getDrip( { tileX, tileY }, seconds );
                }
                if ( drip.isActive && drip.time > 0 ) {
                    const float dx = artX - static_cast<float>( tileX * tileSize ) - drip.x;
                    const float dy = ( artY - static_cast<float>( tileY * tileSize ) - drip.y ) * 1.7F;
                    const float distance = std::max( std::hypot( dx, dy ), 0.5F );
                    for ( int32_t ring = 0; ring < 3; ++ring ) {
                        const float age = drip.time - static_cast<float>( ring ) * 0.22F;
                        const float life = 1.25F - static_cast<float>( ring ) * 0.2F;
                        if ( age <= 0 || age >= life ) {
                            continue;
                        }
                        const float part = age / life;
                        const float radius = 15.0F * std::sqrt( part );
                        const float side = distance - radius;
                        const float width = 1.0F + part * 0.6F;
                        if ( std::fabs( side ) > width * 2 ) {
                            continue;
                        }
                        const float fade = ( 1 - part ) * ( 1 - part );
                        const float crest = std::max( 1 - std::fabs( side ) / width, 0.0F );
                        const float trough = std::max( 1 - std::fabs( side + width * 1.1F ) / width, 0.0F );
                        power += ( crest * 0.55F - trough * 0.16F ) * fade;
                        slopeX += dx / distance * crest * fade * 70;
                        slopeY += dy / distance * crest * fade * 70;
                    }
                }

                colors[i] = packColor( mix( unpackColor( colors[i] ), power > 0 ? look.water.bright : Rgb{ 0, 0, 0 }, std::min( std::fabs( power ), 0.8F ) ),
                                       static_cast<float>( colors[i] >> 24U ) / 255.0F );
                shapes[i] = ( 120U << 24U ) | ( static_cast<uint32_t>( std::clamp( 128 + static_cast<int32_t>( slopeX ), 0, 255 ) ) << 8U )
                            | static_cast<uint32_t>( std::clamp( 128 + static_cast<int32_t>( slopeY ), 0, 255 ) );
            }
            else if ( gloss == chasmGloss ) {
                const float wall = static_cast<float>( ( shapes[i] >> 16U ) & 255U ) * ( 1 / 255.0F );
                const int32_t deepX = place.x + i - camera.x * 2 / 5;
                const int32_t deepY = place.y - camera.y * 2 / 5;
                const Rgb stone = unpackColor( _top.colors[_top.getIndex( wrap( deepX * 3 / 2, _top.width ), wrap( deepY * 3 / 2, _top.height ) )] ) * 0.30F;
                // The fog at the bottom.
                const float cloud = getCloud( static_cast<float>( deepX ) * step * 0.45F + seconds * 2.0F, static_cast<float>( deepY ) * step * 0.45F - seconds );
                const float fog = std::clamp( ( cloud - 0.35F ) * 2.4F, 0.0F, 1.0F );
                const Rgb deep = mix( stone, look.abyss, 0.25F + fog * 0.6F );
                colors[i] = packColor( mix( deep, unpackColor( colors[i] ), wall ), look.abyssGlow * fog * ( 1 - wall ) );
                shapes[i] &= 0x00FFFFFFU;
                if ( wall < 0.2F ) {
                    shapes[i] = 0x00808080U;
                }
            }
        }
    }

    float Ground::getCloud( const float x, const float y ) const
    {
        const float floorX = std::floor( x );
        const float floorY = std::floor( y );
        const size_t x0 = static_cast<size_t>( static_cast<uint32_t>( static_cast<int32_t>( floorX ) ) & static_cast<uint32_t>( cloudSize - 1 ) );
        const size_t y0 = static_cast<size_t>( static_cast<uint32_t>( static_cast<int32_t>( floorY ) ) & static_cast<uint32_t>( cloudSize - 1 ) );
        const size_t x1 = ( x0 + 1 ) & static_cast<size_t>( cloudSize - 1 );
        const size_t y1 = ( y0 + 1 ) & static_cast<size_t>( cloudSize - 1 );
        const float dx = x - floorX;
        const float dy = y - floorY;
        const float * upper = _clouds.data() + y0 * static_cast<size_t>( cloudSize );
        const float * lower = _clouds.data() + y1 * static_cast<size_t>( cloudSize );
        return ( upper[x0] * ( 1 - dx ) + upper[x1] * dx ) * ( 1 - dy ) + ( lower[x0] * ( 1 - dx ) + lower[x1] * dx ) * dy;
    }

    // The tile and everything around it.
    struct Ground::Neighbours
    {
        Pos pos;
        const std::function<TileType( const Pos & )> & getType;

        TileType get( const int32_t dx, const int32_t dy ) const
        {
            return getType( { pos.x + dx, pos.y + dy } );
        }

        bool isWall( const int32_t dx, const int32_t dy ) const
        {
            return isWallType( get( dx, dy ) );
        }
    };

    uint32_t Ground::_getTopPixel( const Neighbours & around, const float x, const float y, const int32_t globalX, const int32_t globalY, uint32_t & shape ) const
    {
        // Coordinates are relative to the tile, 'y' starts from -wallLift.
        const size_t index = _top.getIndex( wrap( globalX, _top.width ), wrap( globalY, _top.height ) );
        uint32_t color = _top.colors[index];
        shape = _top.shapes[index];

        const auto isOpen = [&around]( const int32_t dx, const int32_t dy ) { return !around.isWall( dx, dy ); };

        constexpr float lift{ static_cast<float>( wallLift ) };
        const bool isFaceVisible = isOpen( 0, 1 );
        const float bottom = isFaceVisible ? static_cast<float>( wallFaceTop ) : tileLength - lift;

        // The distance to the border of the top.
        float distance = 100;
        // The coordinate along the closest border.
        bool isHorizontal = false;
        if ( isOpen( 0, -1 ) ) {
            distance = y + lift;
            isHorizontal = true;
        }
        if ( isFaceVisible && bottom - y < distance ) {
            distance = bottom - y;
            isHorizontal = true;
        }
        if ( isOpen( -1, 0 ) && x < distance ) {
            distance = x;
            isHorizontal = false;
        }
        if ( isOpen( 1, 0 ) && tileLength - x < distance ) {
            distance = tileLength - x;
            isHorizontal = false;
        }

        if ( distance > 9 ) {
            for ( int32_t dy = -1; dy <= 1; dy += 2 ) {
                for ( int32_t dx = -1; dx <= 1; dx += 2 ) {
                    if ( isOpen( dx, dy ) && !isOpen( dx, 0 ) && !isOpen( 0, dy ) ) {
                        const float cornerX = dx < 0 ? x : tileLength - x;
                        const float cornerY = dy < 0 ? y + lift : tileLength - lift - y;
                        if ( cornerX < 9 && cornerY < 9 && std::max( cornerX, cornerY ) < distance ) {
                            distance = std::max( cornerX, cornerY );
                            isHorizontal = cornerY > cornerX;
                        }
                    }
                }
            }
        }

        if ( distance > 9 ) {
            return color;
        }

        const GroundLook & look = getLook();
        const float step = 1.0F / static_cast<float>( _scale );
        const float artX = static_cast<float>( globalX ) * step;
        const float artY = static_cast<float>( globalY ) * step;
        const float rough = getSmoothNoise( artX / 4, artY / 4, 4096, 421 );

        if ( _lookId == 2 || _lookId == 3 ) {
            // Natural rock: the edge is uneven and a bit brighter.
            const float inside = distance + ( rough - 0.5F ) * 3.0F;
            if ( inside < 0.8F ) {
                return packColor( look.top.dark * 0.8F, 0 );
            }
            const float power = std::max( 1 - inside / 6.5F, 0.0F );
            const float part = getNoise( static_cast<int32_t>( artX * 2 ), static_cast<int32_t>( artY * 2 ), 422 );
            return packColor( mix( unpackColor( color ), look.wall.get( 0.30F + rough * 0.40F + part * 0.06F ) * 0.78F, power * power * 0.9F ),
                              static_cast<float>( color >> 24U ) / 255.0F );
        }

        const float inside = distance + ( rough - 0.5F ) * ( _lookId == 5 ? 0.2F : 1.1F );
        if ( inside < 0.7F || ( inside > 6.6F && inside < 7.4F ) ) {
            return packColor( look.top.dark * 0.7F, 0 );
        }
        if ( inside >= 7.4F ) {
            return color;
        }

        if ( _lookId == 5 && std::fabs( inside - 3.4F ) < 0.9F ) {
            shape = setGloss( shape, 0.85F );
            return packColor( Rgb{ 176, 126, 48 } * ( 0.72F + rough * 0.5F ), 0 );
        }

        // Border stones.
        const float along = isHorizontal ? artX : artY;
        const float length = _lookId == 1 ? 12.0F : 24.0F;
        const float shift = std::fmod( along + 1024 * length + rough, length );
        if ( _lookId != 5 && ( shift < 0.8F ) ) {
            return packColor( look.top.dark * 0.7F, 0 );
        }
        const int32_t stoneId = static_cast<int32_t>( std::floor( along / length ) );
        const float tone = 0.30F + rough * 0.24F + getNoise( stoneId, isHorizontal ? 1 : 2, 423 ) * 0.14F + ( inside < 2.0F ? 0.16F : 0.0F );
        const Ramp & ramp = _lookId == 5 ? look.floor : look.wall;
        // Round edges of stones.
        const int32_t bevel = inside < 1.9F ? -1 : ( inside > 5.4F ? 1 : 0 );
        if ( bevel != 0 ) {
            const uint32_t slope = static_cast<uint32_t>( 128 + bevel * 34 );
            shape = ( shape & 0xFFFF0000U ) | ( isHorizontal ? ( 128U << 8U ) | slope : ( slope << 8U ) | 128U );
        }
        return packColor( ramp.get( tone ) * 0.80F, 0 );
    }

    void Ground::bake( const Pos & pos, const std::function<TileType( const Pos & )> & getType, GroundTile & tile ) const
    {
        const Neighbours around{ pos, getType };
        const TileType type = around.get( 0, 0 );
        const GroundLook & look = getLook();
        const int32_t size = tileSize * _scale;
        const float step = 1.0F / static_cast<float>( _scale );
        const int32_t startX = pos.x * size;
        const int32_t startY = pos.y * size;

        GroundPixels & out = tile.pixels;
        if ( out.width != size || out.height != size ) {
            out.resize( size, size );
        }
        tile.isAnimated = false;
        tile.light = {};

        const auto getPattern = []( const GroundPixels & pattern, const int32_t x, const int32_t y ) { return pattern.getIndex( wrap( x, pattern.width ), y ); };

        if ( isWallType( type ) ) {
            const bool isFaceVisible = type != TileType::NOTHING && !around.isWall( 0, 1 );
            const GroundPixels & face = type == TileType::CRACKED_WALL ? _crackedFace : _face;
            const bool isCornerLeft = around.isWall( -1, 1 );
            const bool isCornerRight = around.isWall( 1, 1 );
            const Neighbours below{ { pos.x, pos.y + 1 }, getType };

            for ( int32_t py = 0; py < size; ++py ) {
                const float y = ( static_cast<float>( py ) + 0.5F ) * step;
                for ( int32_t px = 0; px < size; ++px ) {
                    const float x = ( static_cast<float>( px ) + 0.5F ) * step;
                    const size_t index = out.getIndex( px, py );
                    if ( isFaceVisible && py >= wallFaceTop * _scale ) {
                        const size_t source = getPattern( face, startX + px, py - wallFaceTop * _scale );
                        // Corners of the room are darker.
                        const float distance = std::min( isCornerLeft ? x : 100.0F, isCornerRight ? tileLength - x : 100.0F );
                        out.colors[index] = shade( face.colors[source], std::min( 0.50F + distance * 0.045F, 1.0F ) );
                        out.shapes[index] = face.shapes[source];
                    }
                    else if ( !isFaceVisible && y >= static_cast<float>( tileSize - wallLift ) ) {
                        out.colors[index] = _getTopPixel( below, x, y - tileLength, startX + px, startY + py, out.shapes[index] );
                    }
                    else {
                        out.colors[index] = _getTopPixel( around, x, y, startX + px, startY + py, out.shapes[index] );
                    }

                    if ( type == TileType::CRACKED_WALL && !isFaceVisible ) {
                        // Only the top is visible: cracks are there.
                        Point point;
                        point.color = { 1, 1, 1 };
                        addBreak( point, static_cast<float>( pos.x * tileSize ) + x, y, tileLength / 2 - static_cast<float>( wallLift ) );
                        out.colors[index] = shade( out.colors[index], std::max( point.color.r, 0.15F ) );
                    }
                }
            }
        }
        else {
            const bool isWallAbove = around.isWall( 0, -1 );
            const bool isWallLeft = around.isWall( -1, 0 );
            const bool isWallRight = around.isWall( 1, 0 );
            const bool isWallBelow = around.isWall( 0, 1 );
            const bool isTopBelow = isWallBelow && around.get( 0, 1 ) != TileType::NOTHING;
            const bool isPassage = type == TileType::DOORWAY || type == TileType::CLOSED_BARS || type == TileType::LOCKED_DOOR;
            const bool isHorizontalPassage = isWallAbove && isWallBelow;
            const Neighbours below{ { pos.x, pos.y + 1 }, getType };

            const bool isLiquid = type == TileType::WATER || type == TileType::CHASM;
            constexpr float waterDrop{ 9 };
            tile.isAnimated = isLiquid;
            const auto isBank = [&around, type]( const int32_t dx, const int32_t dy ) { return around.get( dx, dy ) != type; };
            const float bottom = isWallBelow ? static_cast<float>( tileSize - wallLift ) : tileLength;

            // How many tiles of the chasm are above: its wall is visible there.
            int32_t above = 0;
            while ( type == TileType::CHASM && above < 3 && !isBank( 0, -above - 1 ) ) {
                ++above;
            }

            for ( int32_t py = 0; py < size; ++py ) {
                const float y = ( static_cast<float>( py ) + 0.5F ) * step;
                for ( int32_t px = 0; px < size; ++px ) {
                    const float x = ( static_cast<float>( px ) + 0.5F ) * step;
                    const size_t index = out.getIndex( px, py );
                    if ( isTopBelow && y >= static_cast<float>( tileSize - wallLift ) ) {
                        out.colors[index] = _getTopPixel( below, x, y - tileLength, startX + px, startY + py, out.shapes[index] );
                        continue;
                    }

                    const float artX = static_cast<float>( pos.x * tileSize ) + x;
                    const float artY = static_cast<float>( pos.y * tileSize ) + y;
                    const size_t source = _floor.getIndex( wrap( startX + px, _floor.width ), wrap( startY + py, _floor.height ) );
                    uint32_t color = _floor.colors[source];
                    uint32_t shape = _floor.shapes[source];

                    // Big soft spots, so the floor does not look the same everywhere.
                    const float spot = getSmoothNoise( artX / 110, artY / 110, 1024, 77 );
                    float power = 0.76F + spot * 0.36F;

                    // Shadows of walls.
                    if ( isWallAbove ) {
                        power *= std::min( 0.42F + y * 0.040F, 1.0F );
                    }
                    if ( isWallLeft ) {
                        power *= std::min( 0.60F + x * 0.040F, 1.0F );
                    }
                    if ( isWallRight ) {
                        power *= std::min( 0.60F + ( tileLength - x ) * 0.040F, 1.0F );
                    }

                    if ( isPassage ) {
                        // Side posts and the threshold.
                        const float along = isHorizontalPassage ? x : y;
                        if ( along > 14 && along < 33 ) {
                            const size_t stone = _face.getIndex( wrap( startX + startY + px + py, _face.width ),
                                                                 ( 4 * _scale + ( isHorizontalPassage ? py : px ) ) % ( _face.height - 8 * _scale ) + 4 * _scale );
                            color = _face.colors[stone];
                            shape = _face.shapes[stone];
                            power *= along < 15 || along > 32 ? 0.35F : 0.86F;
                        }
                    }

                    color = shade( color, power );

                    if ( isLiquid ) {
                        const float uneven = getSmoothNoise( artX / 5, artY / 5, 2048, 431 ) * 4.5F + getSmoothNoise( artX, artY, 4096, 432 ) * 0.9F;
                        float distance = 100;
                        if ( isBank( -1, 0 ) ) {
                            distance = std::min( distance, x );
                        }
                        if ( isBank( 1, 0 ) ) {
                            distance = std::min( distance, tileLength - x );
                        }
                        if ( isBank( 0, 1 ) ) {
                            distance = std::min( distance, bottom - y );
                        }
                        if ( isBank( 0, -1 ) ) {
                            distance = std::min( distance, y );
                        }
                        // Corners of the bank.
                        for ( int32_t dy = -1; dy <= 1; dy += 2 ) {
                            for ( int32_t dx = -1; dx <= 1; dx += 2 ) {
                                if ( isBank( dx, dy ) && !isBank( dx, 0 ) && !isBank( 0, dy ) ) {
                                    distance = std::min( distance, std::hypot( dx < 0 ? x : tileLength - x, dy < 0 ? y : tileLength - y ) );
                                }
                            }
                        }
                        const float inside = distance - uneven;
                        // The water is lower than the floor, so the stone under the edge is visible.
                        const float edge = y - uneven;

                        if ( type == TileType::WATER ) {
                            if ( inside > 0 && isBank( 0, -1 ) && edge < waterDrop ) {
                                const size_t stone = _face.getIndex( wrap( startX + px + 20 * _scale, _face.width ), ( py + 14 * _scale ) % _face.height );
                                color = shade( _face.colors[stone], 0.62F - edge / waterDrop * 0.34F );
                                shape = setGloss( _face.shapes[stone], 0.5F );
                            }
                            else if ( inside > 0 ) {
                                // The bottom is visible near the bank.
                                const float depth = rise( 0, 15, isBank( 0, -1 ) ? std::min( inside, edge - waterDrop + 5 ) : inside );
                                const Rgb stone = unpackColor( color );
                                const Rgb deep = mix( look.water.dark, look.water.middle, 0.42F );
                                const Rgb tinted{ stone.r * look.water.middle.r / 90, stone.g * look.water.middle.g / 90, stone.b * look.water.middle.b / 90 };
                                const Rgb shallow = mix( stone * 0.55F, tinted, 0.65F );
                                color = packColor( mix( shallow * 0.8F, deep, depth * 0.94F ),
                                                   std::max( static_cast<float>( color >> 24U ) / 255.0F * ( 1 - depth ), look.waterGlow * depth ) );
                                shape = ( waterGloss << 24U ) | ( static_cast<uint32_t>( std::min( inside * 8, 255.0F ) ) << 16U ) | 0x8080U;
                            }
                            else if ( inside > -1.8F ) {
                                // The wet edge of stones.
                                color = shade( color, 0.48F );
                                shape = setGloss( shape, 0.9F );
                            }
                        }
                        else if ( inside > 0 ) {
                            const float down = static_cast<float>( above * tileSize ) + y;
                            const float wallDepth = 58 + getSmoothNoise( artX / 6, 0.5F, 2048, 433 ) * 22;
                            const size_t stone = _face.getIndex( wrap( startX + px + 60 * _scale, _face.width ),
                                                                 ( above * size + py ) % ( _face.height - 10 * _scale ) + 5 * _scale );
                            const float visible = above * tileSize < 100 ? std::clamp( 1 - down / wallDepth, 0.0F, 1.0F ) : 0.0F;
                            // The other sides of the chasm hide the light.
                            const float side = std::min( { 0.25F + inside * 0.075F, 1.0F } );
                            color = shade( _face.colors[stone], ( 0.15F + visible * 0.75F ) * side );
                            shape = ( chasmGloss << 24U ) | ( static_cast<uint32_t>( visible * 255 ) << 16U ) | ( _face.shapes[stone] & 0xFFFFU );
                        }
                        else if ( inside > -1.6F ) {
                            // The broken edge.
                            color = shade( color, isBank( 0, -1 ) && y < 8 ? 0.35F : 1.45F );
                        }
                    }

                    out.colors[index] = color;
                    out.shapes[index] = shape;
                }
            }
        }

        // Glowing pixels light everything around them.
        std::array<uint64_t, 3> sum{};
        for ( const uint32_t color : out.colors ) {
            const uint32_t glow = color >> 24U;
            if ( glow > 24 ) {
                sum[0] += ( ( color >> 16U ) & 255U ) * glow;
                sum[1] += ( ( color >> 8U ) & 255U ) * glow;
                sum[2] += ( color & 255U ) * glow;
            }
        }
        const double count = static_cast<double>( out.colors.size() ) * 255.0 * 255.0;
        tile.light = { static_cast<float>( static_cast<double>( sum[0] ) / count ), static_cast<float>( static_cast<double>( sum[1] ) / count ),
                       static_cast<float>( static_cast<double>( sum[2] ) / count ) };
    }
}
