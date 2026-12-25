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
#include <vector>

#include "game_mode.h"

class Army;
class Artifact;
class Funds;
class Heroes;
class IStreamBase;
class OStreamBase;

namespace Maps
{
    class Tile;
}

// The dungeon is a game mode in which a single hero explores randomly generated floors, one after another. There are no towns and no days.
// Every step burns the torch, artifacts are the equipment and the death of the hero ends the run.
namespace Dungeon
{
    enum class HeroClass : uint8_t
    {
        KNIGHT,
        BARBARIAN,
        OUTCAST,

        // IMPORTANT! Put all new classes just above this line.
        COUNT
    };

    // Everything about the current run that is not a part of the world.
    struct Run
    {
        HeroClass heroClass{ HeroClass::KNIGHT };
        uint32_t seed{ 0 };

        // Floors are counted from 1.
        int32_t floor{ 0 };

        // The number of steps left before the torch burns out.
        int32_t torch{ 0 };
        int32_t steps{ 0 };

        int32_t stairsTile{ -1 };
        int32_t stairsGuardTile{ -1 };

        // Hunters which have not noticed the hero yet and the ones which are chasing him.
        std::vector<int32_t> sleepingHunters;
        std::vector<int32_t> awakeHunters;

        // A guard which has let the hero pass by.
        int32_t fooledGuardTile{ -1 };

        // The ability of the hero's class can be used only once per floor.
        bool isAbilityUsed{ false };
        // Every victory makes the Barbarian stronger until he leaves the floor.
        int32_t attackBonus{ 0 };

        int32_t fightsWon{ 0 };
        uint32_t creaturesLost{ 0 };
        // Creatures that were lost on the current floor.
        std::map<int32_t, uint32_t> fallenCreatures;

        // Artifacts which have been already placed in the dungeon.
        std::vector<int32_t> usedArtifacts;

        // The last enemy the hero has fought with.
        std::string lastEnemy;

        // These members are not saved.
        bool isStairsTaken{ false };
        bool isFinished{ false };
    };

    OStreamBase & operator<<( OStreamBase & stream, const Run & run );
    IStreamBase & operator>>( IStreamBase & stream, Run & run );

    // Returns true if the dungeon is being played at the moment.
    bool isActive();

    Run & getRun();

    // Shows the hero selection screen and starts a new run or continues the saved one.
    fheroes2::GameMode startRun();

    fheroes2::GameMode enterNextFloor();

    // Must be called once the hero has appeared on a new floor.
    void onFloorEntered();

    // Checks whether the hero went down the stairs, died or escaped from the dungeon. The run is saved if none of these happened.
    fheroes2::GameMode checkRunState();

    // There is only one save file. It is updated automatically.
    bool saveRun();

    // Asks whether the player wants to leave the dungeon.
    fheroes2::GameMode leaveRun();

    void showRunInfo();

    // Must be called after every step of the hero.
    void onHeroMoved( Heroes & hero );

    int32_t getScoutingDistance( const int32_t distance );

    // Returns true if monsters on this tile do not attack the hero passing by.
    bool isGuardIgnoringHero( const int32_t guardTile, const Heroes & hero );

    void onStairsVisited( Heroes & hero );
    void onTempleVisited( Heroes & hero );

    // Must be called before a fight with monsters on the adventure map.
    void prepareGuards( Maps::Tile & tile );

    void onBattleFinished( Army & army, const std::map<int32_t, uint32_t> & creaturesBeforeBattle, const std::string & enemyName, const bool isVictory );
    void onGuardsDefeated( Heroes & hero, const int32_t guardTile );

    std::map<int32_t, uint32_t> countCreatures( const Army & army );

    // The hero has a limited number of places for artifacts of every type. If there is no place the player has to choose which artifact to keep.
    bool equipArtifact( Heroes & hero, const Artifact & artifact );

    Funds getArtifactPrice( const Artifact & artifact );

    // Returns the name of the place where the hero wears this artifact.
    std::string getArtifactSlotName( const int32_t artifactId );
}
