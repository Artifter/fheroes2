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

#include <array>
#include <cstdint>
#include <vector>

#include "dungeon_world.h"

namespace Dungeon
{
    enum class Rarity : uint8_t
    {
        COMMON,
        RARE,
        LEGENDARY
    };

    // Artifacts of the same family transform the hero when he carries enough of them.
    enum class Family : uint8_t
    {
        NONE,
        FIRE,
        STORM,
        ICE,
        DEATH,
        GOLD,
        DRAGON
    };

    // The number of artifacts of one family which is needed for a transformation.
    inline constexpr int32_t transformationSize{ 3 };

    // An artifact with a power. All functions are optional.
    struct ItemInfo
    {
        // Unique, starts from 1. It is an index in getItems() + 1.
        int32_t id{ 0 };
        // Artifact ID from artifact.h, only for the image.
        int32_t artifactId{ 0 };
        const char * name{ "" };
        // One short sentence in plain words.
        const char * description{ "" };
        Rarity rarity{ Rarity::COMMON };
        Family family{ Family::NONE };
        // It cannot be found. The hero gets it for the artifacts of its family.
        bool isTransformation{ false };
        // Images of two artifacts. The hero gets this combination when he has both of them, it cannot be found as well.
        std::array<int32_t, 2> parents{};
        // A shadow of the hero stands at OwnedItem::pos.
        bool hasShadow{ false };

        // Changes permanent parameters.
        void ( *updateStats )( HeroStats & stats, const World & world ){ nullptr };
        void ( *onPickup )( World & world, OwnedItem & item ){ nullptr };
        void ( *onNewFloor )( World & world, OwnedItem & item ){ nullptr };
        // After every turn of the hero, before the enemies move.
        void ( *onTurn )( World & world, OwnedItem & item ){ nullptr };
        // After the hero has made a step.
        void ( *onStep )( World & world, OwnedItem & item, const Pos & from ){ nullptr };
        // Changes the attack before it happens.
        void ( *onAttack )( World & world, OwnedItem & item, Attack & attack ){ nullptr };
        // After all other items have changed the attack, for those who multiply the damage. The order of items must not be important.
        void ( *onAttackReady )( World & world, OwnedItem & item, Attack & attack ){ nullptr };
        // After the attack with all its consequences.
        void ( *onAttackDone )( World & world, OwnedItem & item, const Attack & attack ){ nullptr };
        // The hero (or an effect caused by him) has hurt the target. Check damage.depth to avoid endless chains.
        void ( *onHit )( World & world, OwnedItem & item, Actor & target, const Damage & damage ){ nullptr };
        void ( *onKill )( World & world, OwnedItem & item, const Actor & target, const Damage & damage ){ nullptr };
        // The hero is about to be hurt. The amount can be changed, 0 cancels the damage.
        void ( *onHurt )( World & world, OwnedItem & item, Damage & damage ){ nullptr };
        // The hero is about to die. Return true to save him (his health must be restored by this function).
        bool ( *onDeath )( World & world, OwnedItem & item ){ nullptr };
        void ( *onAbility )( World & world, OwnedItem & item ){ nullptr };
        // The hero wants to buy something but some gold is missing. Return true if the item has paid the rest.
        bool ( *onPoor )( World & world, OwnedItem & item, const int32_t missingGold ){ nullptr };
        void ( *onRoomCleared )( World & world, OwnedItem & item ){ nullptr };

        bool isCombination() const
        {
            return parents.front() != 0;
        }
    };

    const std::vector<ItemInfo> & getItems();
    const ItemInfo & getItem( const int32_t itemId );

    // Returns the ID of a random item that the hero does not have and which is not on the floor. The luck of the hero makes better items more frequent.
    // Artifacts that suit the others of the hero are found more often.
    int32_t getRandomItem( World & world, const Rarity minRarity = Rarity::COMMON );

    int32_t getItemPrice( const int32_t itemId );

    const char * getFamilyName( const Family family );
    // The number of artifacts of this family which the hero carries.
    int32_t countFamily( const World & world, const Family family );
    // Returns 0 if there is nothing for this family.
    int32_t getTransformation( const Family family );

    // Returns the ID of a combination which the hero does not have yet but would get together with this artifact, otherwise 0.
    int32_t getNextCombination( const World & world, const int32_t itemId );
    // The other artifact of the combination.
    int32_t getPartner( const int32_t combinationId, const int32_t itemId );
}
