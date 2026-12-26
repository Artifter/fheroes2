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

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "dungeon_world.h"

namespace Dungeon
{
    struct EnemyInfo
    {
        // Index in getEnemies().
        int32_t kind{ 0 };
        // Monster::MonsterType, only for the image.
        int32_t monsterId{ 0 };
        const char * name{ "" };
        // One short sentence: what it does and how to beat it.
        const char * description{ "" };
        // The same for the real time, if the enemy fights in another way there.
        const char * fastDescription{ "" };

        int32_t hp{ 1 };
        int32_t damage{ 1 };
        int32_t gold{ 1 };

        bool isFlying{ false };
        bool isGhost{ false };
        bool isHeavy{ false };
        bool isBoss{ false };

        // Where it lives and how expensive it is for the generator. 0 means that it never appears on its own.
        Theme theme{ Theme::CRYPT };
        int32_t cost{ 1 };

        // Performs the action which was announced in actor.intent, or something else if it is not possible anymore, and then announces the next one.
        // It is called once per turn for awake enemies which are not stunned or frozen. Use World::addEvent() and other methods of the world.
        void ( *act )( World & world, Actor & self ){ nullptr };
        void ( *onDeath )( World & world, const Actor & self ){ nullptr };
        // The enemy was hurt but is still alive.
        void ( *onHurt )( World & world, Actor & self, const Damage & damage ){ nullptr };
    };

    const std::vector<EnemyInfo> & getEnemies();
    const EnemyInfo & getEnemy( const int32_t kind );

    // Creates an enemy which is ready to be placed. Deeper floors make enemies stronger.
    Actor makeEnemy( const int32_t kind, const int32_t depth );

    // The hero strikes several times during one turn in the real time, so enemies need more health to do anything at all.
    void hardenEnemy( Actor & actor, const int32_t depth );

    // Called before an enemy is hurt. Returns the rest of the damage: some enemies can block it. 0 means that nothing happens.
    int32_t absorbDamage( World & world, Actor & target, const Damage & damage );

    // Turns a new enemy into a stronger one with one of the traits. It is never used for bosses.
    void makeElite( Actor & actor );
    // Both texts are not translated yet and empty if there is no trait.
    const char * getTraitName( const Trait trait );
    const char * getTraitDescription( const Trait trait );
    // The translated name together with the trait.
    std::string getActorName( const Actor & actor );

    // Returns kinds of enemies with the total cost close to the budget.
    std::vector<int32_t> getRandomGroup( World & world, const int32_t budget );

    // Returns -1 if there is no boss on this floor.
    int32_t getBossKind( const int32_t depth );
    // There are several possible bosses for every such floor.
    int32_t getRandomBossKind( World & world );
}
