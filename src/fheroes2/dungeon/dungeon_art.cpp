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

#include "dungeon_art.h"

#include <algorithm>
#include <cassert>
#include <map>
#include <vector>

#include "dungeon_view.h"
#include "game_assets.h"
#include "icn.h"
#include "image.h"
#include "zzlib.h"

namespace
{
    struct LoadedArt
    {
        std::array<uint32_t, 256> colors{};
        std::vector<fheroes2::Sprite> images;
        std::vector<fheroes2::Sprite> menuImages;
    };

    LoadedArt loadArt( const Dungeon::ArtSet & art )
    {
        LoadedArt result;

        result.colors.fill( 0xFF000000U );
        for ( size_t i = 0; i < std::min( art.colorCount, result.colors.size() - 1 ); ++i ) {
            result.colors[i + 1] = 0xFF000000U | art.colors[i];
        }

        const std::vector<uint8_t> pixels = Compression::unzipData( art.data, art.dataSize, art.pixelCount );
        if ( pixels.size() != art.pixelCount ) {
            // The original pictures will be used.
            assert( 0 );
            return result;
        }

        const uint8_t * in = pixels.data();

        for ( size_t i = 0; i < art.frameCount; ++i ) {
            const Dungeon::ArtFrame & frame = art.frames[i];
            fheroes2::Sprite image( frame.width, frame.height, frame.x, frame.y );
            fheroes2::Sprite menuImage( frame.width, frame.height, frame.x, frame.y );

            for ( int32_t y = 0; y < frame.height; ++y ) {
                for ( int32_t x = 0; x < frame.width; ++x, ++in ) {
                    const ptrdiff_t offset = static_cast<ptrdiff_t>( y ) * frame.width + x;
                    const uint8_t transform = *in == 0 ? 1 : 0;
                    image.image()[offset] = *in;
                    image.transform()[offset] = transform;
                    // Always the neutral place of the pattern: there is no dithering, it is too noisy on small pictures.
                    menuImage.image()[offset] = *in == 0 ? static_cast<uint8_t>( 0 ) : Dungeon::getNearestColorId( result.colors[*in], 1, 0 );
                    menuImage.transform()[offset] = transform;
                }
            }

            result.images.push_back( std::move( image ) );
            result.menuImages.push_back( std::move( menuImage ) );
        }

        return result;
    }

    // Returns nullptr if there are only original pictures.
    const LoadedArt * getArt( const int32_t icnId )
    {
        static std::map<int32_t, LoadedArt> cache;

        if ( icnId != ICN::WOLF ) {
            return nullptr;
        }

        auto iter = cache.find( icnId );
        if ( iter == cache.end() ) {
            iter = cache.emplace( icnId, loadArt( Dungeon::getWolfArt() ) ).first;
        }

        return iter->second.images.empty() ? nullptr : &iter->second;
    }
}

namespace Dungeon
{
    const fheroes2::Sprite & getCreatureImage( const int32_t icnId, const uint32_t frame )
    {
        const LoadedArt * art = getArt( icnId );
        return art != nullptr && frame < art->images.size() ? art->images[frame] : Assets::getImage( icnId, frame );
    }

    uint32_t getCreatureImageCount( const int32_t icnId )
    {
        const LoadedArt * art = getArt( icnId );
        return art != nullptr ? static_cast<uint32_t>( art->images.size() ) : Assets::getImageCount( icnId );
    }

    const std::array<uint32_t, 256> * getArtColors( const fheroes2::Sprite & sprite )
    {
        const LoadedArt * art = getArt( ICN::WOLF );
        if ( art == nullptr ) {
            return nullptr;
        }

        const auto isSame = [&sprite]( const fheroes2::Sprite & image ) { return &image == &sprite; };
        return std::any_of( art->images.begin(), art->images.end(), isSame ) ? &art->colors : nullptr;
    }

    const fheroes2::Sprite & getCreatureMenuImage( const int32_t icnId, const uint32_t frame )
    {
        const LoadedArt * art = getArt( icnId );
        return art != nullptr && frame < art->menuImages.size() ? art->menuImages[frame] : Assets::getImage( icnId, frame );
    }
}
