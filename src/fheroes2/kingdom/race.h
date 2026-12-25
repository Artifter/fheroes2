/***************************************************************************
 *   fheroes2: https://github.com/ihhub/fheroes2                           *
 *   Copyright (C) 2019 - 2025                                             *
 *                                                                         *
 *   Free Heroes2 Engine: http://sourceforge.net/projects/fheroes2         *
 *   Copyright (C) 2009 by Andrey Afletdinov <fheroes2@gmail.com>          *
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

#pragma once

#include <cstdint>

namespace Race
{
    enum
    {
        NONE = 0x00,
        KNGT = 0x01,
        BARB = 0x02,
        SORC = 0x04,
        WRLK = 0x08,
        WZRD = 0x10,
        NECR = 0x20,
        MULT = 0x40,
        RAND = 0x80,
        // The Neutral faction: a playable race with its own castle whose dwellings are populated by neutral creatures.
        // Do not confuse it with NONE which means that there is no race at all.
        NEUT = 0x100,

        // The races which have their own hero class. The Neutral race has its own castle but it has to hire heroes of other races.
        ALL_WITH_HEROES = KNGT | BARB | SORC | WRLK | WZRD | NECR,
        ALL = ALL_WITH_HEROES | NEUT
    };

    const char * String( int race );
    const char * DoubleLinedString( int race );

    // Returns any of the playable races.
    int Rand();
    // Returns any of the races which have their own hero class.
    int getRandomHeroRace();

    bool hasOwnHeroes( const int race );

    int IndexToRace( const int index );

    uint32_t getRaceIcnIndex( const int race, const bool isActivePlayer );

    int getNextRace( const int race );
    int getPreviousRace( const int race );

    // These functions are similar to the functions above but they skip races which do not have their own hero class.
    int getNextHeroRace( const int race );
    int getPreviousHeroRace( const int race );

    bool isMagicalRace( const int race );
    bool isEvilRace( const int race );
}
