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
#include <map>
#include <string>

#include "game_mode.h"

class Army;
class Heroes;

// The dungeon is a game mode in which a single hero explores randomly generated floors, one after another. There are no towns and no days.
// Every step burns the torch and the death of the hero ends the run.
namespace Dungeon
{
    // Returns true if the dungeon is being played at the moment.
    bool isActive();

    // Shows the hero selection screen and starts a new run.
    fheroes2::GameMode startRun();

    fheroes2::GameMode enterNextFloor();

    // Must be called once the hero has appeared on a new floor.
    void onFloorEntered();

    // Checks whether the hero went down the stairs, died or escaped from the dungeon.
    fheroes2::GameMode checkRunState();

    // Asks whether the player wants to leave the dungeon.
    fheroes2::GameMode leaveRun();

    void showRunInfo();

    // Must be called after every step of the hero.
    void onHeroMoved( Heroes & hero );

    int32_t getScoutingDistance( const int32_t distance );

    // Every victory makes the Barbarian stronger until he leaves the floor.
    int32_t getAttackBonus();

    // Returns true if the monsters on this tile let the hero pass by.
    bool isGuardIgnoringHero( const int32_t guardTile );

    void onStairsVisited( Heroes & hero );
    void onTempleVisited( Heroes & hero );

    std::map<int32_t, uint32_t> countCreatures( const Army & army );
    void onBattleFinished( Heroes & hero, const std::map<int32_t, uint32_t> & creaturesBeforeBattle, const std::string & enemyName, const bool isVictory );

    std::string getFloorText();
    std::string getTorchText();
}
